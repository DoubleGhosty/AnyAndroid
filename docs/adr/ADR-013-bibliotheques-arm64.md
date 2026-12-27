# ADR-013 : bibliothèques natives ARM64 par traduction

- **Statut** : accepté, en cours (22 décembre 2026 ; A1 à A5 faits le même jour : MuPDF viewer, e2e `process-mupdf-arm64`)
- **Étape** : G4 (≈ 25 % de l'étape)

## Contexte

La couche native (ADR-009) charge les `.so` x86_64 d'un APK (`lib/x86_64`) sur les shims de
bionic. La plupart des applications du Play Store ne livrent pourtant que `lib/arm64-v8a` : sans
traduction, leur code natif est refusé (« ARM », comme bionic refuse une autre architecture) et
l'application s'arrête à son `System.loadLibrary`.

## Décision

Exécuter le code AArch64 par **traduction dynamique** vers x86_64, avec **dynarmic** (licence 0BSD :
interface A64, hôte x86-64, Windows pris en charge, mode utilisateur seulement), intégré ainsi :

1. **Module à part** : le traducteur est une DLL (`aa_arm64.dll`) chargée au premier objet
   `EM_AARCH64`, qui n'exporte que son initialisation. dynarmic et ses dépendances (fmt, mcl,
   tsl-robin-map, xbyak, Zydis, les en-têtes de Boost) restent hors de l'exécutable et de la CI
   ordinaire (option CMake `AA_ARM64`).
2. **Espace d'adresses partagé** : le code ARM et ses données vivent à leur adresse de l'hôte
   (fastmem sans décalage) ; le chargeur ELF existant projette les objets `EM_AARCH64` et applique
   leurs relocations AArch64 (`RELATIVE`, `ABS64`, `GLOB_DAT`, `JUMP_SLOT`, `TLS_TPREL`, `TLSDESC`).
   Les pages de code ARM ne sont pas exécutables pour l'hôte : un appel direct de l'hôte vers elles
   est une faute que le gestionnaire d'exceptions détourne vers l'entrée de l'invité. Le traducteur
   ne lit d'instructions que dans ces pages (`code_ranges`) : celles des bibliothèques, celles que
   l'invité rend exécutables lui-même par `mmap` ou `mprotect`, et les siennes. Ailleurs, un saut
   est `SIGSEGV`/`SEGV_ACCERR`, comme sans `PROT_EXEC`.
3. **Invité → hôte** : chaque import (shims de bionic, liblog, libandroid, JNI…) reçoit un
   trampoline ARM `SVC #n ; RET` ; `CallSVC` convertit AAPCS64 (X0-X7, V0-V7, la pile) vers System V
   et rend X0/X1/V0. Les fonctions variadiques (famille `printf`, `Call*Method`) passent par une
   table qui construit le `va_list` System V ; un `va_list` AAPCS64 reçu est converti.
4. **Hôte → invité** : un point d'entrée System V par fonction ARM appelée par l'hôte
   (initialiseurs, résolveurs IFUNC, `JNI_OnLoad`, méthodes `Java_*`, routines de `pthread_create`,
   comparateurs, gestionnaires de signaux) lance le Jit du fil sur une pile d'invité (8 Mio, dont
   64 Kio de garde) jusqu'au retour vers une adresse sentinelle. Un Jit par fil **et par niveau
   d'imbrication** (invité → hôte → invité), les Jit finis gardés en réserve.
5. **TLS** : `TPIDR_EL0` vers un bloc de contrôle de fil à la disposition de bionic arm64 (garde de
   pile à `[TPIDR + 40]`, TLS statique à 64), un bloc par fil.
6. **Atomiques et mémoire** : LDXR retient l'adresse et la valeur lue, STXR est un `LOCK CMPXCHG` avec
   cette valeur, sans verrou commun aux fils (le choix de QEMU). Limite connue : si un autre fil a remis
   la même valeur entre les deux, STXR réussit, là où un vrai processeur le refuserait ; un
   compare-et-échange ne voit pas non plus la différence. Les atomiques LSE ne sont pas annoncées
   (`getauxval(AT_HWCAP)`) et passent par repli sinon. LDAR est une lecture ordinaire et STLR une
   barrière entière (`XCHG`) : le modèle TSO de l'hôte couvre le reste.
7. **Code modifié** : `IC IVAU`, `mprotect`/`mmap` exécutables, `munmap` invalident les traductions
   des Jit de tous les fils.
8. **Fautes et signaux** : le code traduit accède directement à la mémoire. À la première faute d'une
   instruction, le gestionnaire d'exceptions de dynarmic la refait par `memory.S`, dont les instructions
   sont connues du nôtre : une adresse refusée y devient un résultat, pas une exception qui traverserait
   le Jit. Cette instruction passe ensuite toujours par là. Le bloc s'arrête alors avec des registres exacts
   (dynarmic modifié, voir son `README.aa.md`) et le gestionnaire de l'invité reçoit la trame que
   Linux écrit sur sa pile (`signal_frame.cpp` : `siginfo_t`, `ucontext_t`, ESR) ; ce qu'il y change
   est repris. Sans gestionnaire, le processus finit avec les lignes de `debuggerd`. Un signal envoyé
   à un fil qui traduit attend le prochain arrêt du Jit.

## Jalons

- **A1** : dynarmic construit (option `AA_ARM64`) ; une fonction de calcul d'un `.so` aarch64
  (clang, `aarch64-linux-android26`) chargé par le chargeur ELF s'exécute. Preuve : test unitaire.
- **A2** : imports par trampolines, conversion AAPCS64 → System V (entiers, flottants, pile,
  résultats), variadiques. Preuve : test unitaire (`snprintf`, `malloc`, `strlen`, fichiers).
- **A3** : appels de l'hôte vers l'invité, Jit par fil et imbriqués, pile d'invité, TLS. Preuve :
  test unitaire (initialiseurs, rappels `qsort`, `pthread_create`).
- **A4** : JNI depuis l'invité, `JNI_OnLoad` et `Java_*` ; atomiques, invalidation. Preuve : e2e,
  l'échantillon `native-lib` construit pour arm64 seulement, affiché et vérifié au pixel.
- **A5** : une vraie application du Play Store dont le code natif n'existe qu'en arm64.

## Conséquences

- Le code ARM tourne plus lentement que natif (de l'ordre de ×2 à ×5) et chaque Jit consomme de la
  mémoire pour ses traductions ; un cache plein est vidé puis retraduit.
- Écarts connus : structures mixtes ou HFA passées par valeur, plus de huit arguments flottants. Une
  faute dans une fonction de l'hôte appelée par l'invité (`memcpy(NULL, …)`) ne devient pas un
  signal. Du code déjà traduit que `mprotect` rend non exécutable peut continuer de s'exécuter
  jusqu'au prochain `IC IVAU`.
