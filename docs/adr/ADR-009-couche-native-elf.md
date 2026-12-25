# ADR-009 — Couche native ELF et chargeur x86_64 (G4)

- **Statut** : accepté le 2026-10-17 (étape G4, suite de l'ADR-002 §6 et de l'ADR-003 §5).
- **Contexte** : AnyAndroid a achevé l'étape G3 (J0 à J10) avec un runtime complet exécutant le
  `framework.jar` d'AOSP, la mesure/mise en page et le rendu logiciel Skia, ainsi que la gestion
  interactive des fenêtres et des entrées. La plupart des applications Android du monde réel
  embarquent des bibliothèques natives compilées via le NDK (`.so`). L'étape G4 vise à charger
  et exécuter ces bibliothèques natives x86_64 directement sur le CPU Windows sans émulation
  d'instructions ni machine virtuelle, en garantissant l'étanchéité JNI et le respect du modèle
  de sécurité.

## Décision

1. **Cible x86_64 native stricte** :
   AnyAndroid exécute les bibliothèques `.so` d'architecture x86_64 (ABI `x86_64` du NDK).
   Les architectures ARM/ARM64 restent hors périmètre direct (exigeraient un traducteur binaire
   dynamique lourd type FEX/Box64/libndk_translation).

2. **Chargeur ELF-64 AnyAndroid dédié** (`runtime/elf/`) :
   Un chargeur ELF dynamique x86_64 complet et modulaire est introduit :
   - validation structurelle des en-têtes ELF-64 (`Elf64_Ehdr`, `Elf64_Phdr`, `Elf64_Dyn`) ;
   - projection mémoire via `VirtualAlloc` avec alignement strict sur des pages de 4 Kio ;
   - application des protections mémoire conformes W^X (`PAGE_EXECUTE_READ` pour le code,
     `PAGE_READONLY` pour `.rodata` et `PT_GNU_RELRO`, `PAGE_READWRITE` pour les données) ;
   - moteur de réallocations dynamiques x86_64 (`R_X86_64_RELATIVE`, `R_X86_64_64`,
     `R_X86_64_GLOB_DAT`, `R_X86_64_JUMP_SLOT`, GNU IFUNC `R_X86_64_IRELATIVE`) ;
   - résolution rapide de symboles via `DT_GNU_HASH` (filtre de Bloom + chaînes) et repli `DT_HASH` ;
   - exécution des initialiseurs `DT_INIT` et `DT_INIT_ARRAY` en convention System V AMD64.

3. **Approche Bionic pragmatique par shims System V** :
   Au lieu de charger la bionic binaire d'AOSP et d'intercepter des centaines d'appels système
   Linux non documentés (approche ANDROWIN/ntdroid), AnyAndroid fournit une couche d'émulation
   légère exportant l'ABI standard du NDK en convention `__attribute__((sysv_abi))` :
   - `liblog.so` : `__android_log_print`, `__android_log_write`, `__android_log_vprint` redirigés
     vers le journal structuré d'AnyAndroid (`common/log.h`) ;
   - `libm.so` : fonctions mathématiques directes de la libc (`sin`, `cos`, `pow`, `sqrt`…) ;
   - `libdl.so` : `dlopen`, `dlsym`, `dlclose`, `dlerror` reliés directement au chargeur ELF ;
   - `libc.so` : gestionnaire de mémoire (`malloc`, `free`, `realloc`, `calloc`) dans une arène
     dédiée bornée, opérations mémoire/chaînes (`memcpy`, `strlen`, `strcmp`…), primitives de
     synchronisation pthreads minimales (`pthread_mutex_*`, `pthread_once`), et entrées/sorties
     de fichiers (`open`, `read`, `write`, `close`) branchées sur le VFS (ADR-005).

4. **Intégration JNI complète et étanchéité du runtime** :
   - Connexion de `System.loadLibrary` et `Runtime.nativeLoad` à `ElfLinker` ;
   - Invocation de `JNI_OnLoad(JavaVM*, void*)` en convention System V ABI avec passage de `JavaVM` ;
   - Prise en charge des enregistrements dynamiques via `RegisterNatives` (déjà en place en G1) ;
   - Résolution dynamique des symboles `Java_<paquet>_<classe>_<methode>` pour les méthodes
     non explicitement pré-enregistrées ;
   - Libération du verrou global du runtime (`GIL`) pendant l'exécution du code natif invité,
     avec réacquisition automatique lors des rentrées JNI (`JniAccess`).

5. **Isolation et durcissement (Menaces M6, M10, M11)** :
   - Mémoire native bornée par quota dans une arène virtuelle dédiée ;
   - Gestionnaire d'exceptions vectorielles (VEH) interceptant les violations d'accès (`#AV`/`SIGSEGV`)
     pour remonter une exception Java propre (`InternalError`) au lieu de corrompre l'hôte ;
   - Évolution prévue vers un processus ouvrier (worker) doté d'un jeton restreint (AppContainer /
     Low Integrity) pour l'exécution non fiable.

## Plan de découpage incrémental (G4-J1 à G4-J8)

État au 11 décembre : J1 à J4 faits, dans un seul module `runtime/elf/elf_loader.{h,cpp}`
(`Library`, `Linker`) plutôt que les fichiers séparés prévus ci-dessous ; s'y ajoutent les
relocations empaquetées d'Android (`APS2`) et `RELR`, que lld produit par défaut pour Android.

J5 fait le 11 décembre (`runtime/bionic`, environ 390 symboles) : `libc` (tas, chaînes, ctype,
conversions en `long` de 64 bits, `qsort`/`bsearch` avec comparateur System V, environnement,
`arc4random`, `__cxa_atexit`/`__cxa_finalize`, descripteurs et `struct stat` x86_64 sur le VFS,
flux `FILE` et famille `printf`, `pthread` mutex/cond/once/clés, horloges sur `common/clock.h`,
`errno` aux valeurs Linux, variantes FORTIFY), `libm`, `libdl` (sur le `Linker`) et `liblog`.
Constantes et messages repris de bionic et liblog à `android-17.0.0_r1` (initialiseurs de mutex,
`RTLD_*`, textes de `strerror` générés depuis `bionic_errdefs.h`, messages FORTIFY,
`__android_log_assert`). Écarts au plan ci-dessous : le tas est celui de l'hôte (pas d'arène
bornée), liblog écrit vers un puits fourni par le processus (logcat sur stderr par défaut), et un
`DT_NEEDED` vers `libc.so`, `libm.so`, `libdl.so` ou `liblog.so` n'ouvre aucun fichier : le
`Linker` le satisfait par les shims (`HostLibrary`). Les `va_list` du `.so` sont lues à la main
(`SysvVaList`) ; le `long double` d'Android x86_64 est un binaire128, réduit en `double` pour
l'affichage (jusqu'au 25 décembre ; affiché et lu en entier depuis). Prouvé par les tests unitaires `bionic_*` sur `libaa_bionictest.so` (clang et lld,
`x86_64-linux-android26`, `DT_NEEDED` vers les quatre bibliothèques système), pas encore sur le
vrai framework. Restent hors de J5 : `pthread_create`, signaux, sockets, `mmap`, locale et
caractères larges, `scanf`, TLS ELF et `%fs` (le protecteur de pile lit `%fs:0x28` : J8).

J6 et J7 faits le 12 décembre. J7 : `exec` sert les `lib/x86_64/*.so` de l'APK à
`/data/app/<paquet>/lib/x86_64`, le `nativeLibraryDir` que le service de paquets annonce (en
mémoire, comme `base.apk`). J6 : `Runtime.nativeLoad` d'un chemin sous `/data` charge la
bibliothèque par le `Linker` du processus (`framework-bridge/native_libraries.cpp`) et appelle
`JNI_OnLoad` avec le `JavaVM` du runtime, avec les contrôles et messages de `LoadNativeLibrary`
d'ART (`android-17.0.0_r1`) ; une méthode `native` que `RegisterNatives` n'a pas liée l'est à son
premier appel par son symbole `Java_` (nom court puis long, `MangleForJni`), sinon
`UnsatisfiedLinkError` avec le message de `FindNativeMethod`. Le code natif s'exécute sans le
verrou global : les shims qui touchent le VFS ou le `Linker` le reprennent (`rt::NativeAccess`).
Écarts à ART : un seul espace de noms par processus (ART en tient un par chargeur de classes),
`DT_NEEDED` cherchés dans les dossiers des bibliothèques déjà chargées seulement, chargeur de
classes de `JNI_OnLoad` non remplacé (`FindClass` résout dans la table globale). Prouvé sur le vrai
framework par l'e2e `process-native-lib`.

J8, l'essentiel fait le 12 décembre (`runtime/elf/elf_tls.{h,cpp}`). Choix du `%fs` : sous Windows
x64 la base de `%fs` vaut 0 et un programme ne peut pas la régler (FSGSBASE, que ntdroid utilise,
voit sa base remise à zéro par le système : comportement non contractuel). Une lecture d'un
emplacement de bionic (`%fs:8×k`) fait donc une faute à l'adresse `8×k`. Un gestionnaire VEH,
limité aux plages exécutables des bibliothèques chargées, décode l'instruction à l'adresse fautive
(préfixes, REX, opcode sur 1 à 3 octets, ModRM `[disp32]` avec SIB `0x25`, ou `moffs` de A0-A3),
vérifie que son adresse décodée est l'adresse fautive, puis la corrige en place à longueur égale :
`0x64` → `0x65` et le déplacement vers `gs:0x1480 + 8×index`, l'emplacement du TEB d'un index
`TlsAlloc` (un par emplacement de bionic, tous inférieurs à 64). Le champ d'adresse est écrit avant
le préfixe, sous un verrou : un fil qui exécute l'instruction entre les deux fait encore une faute
et attend. Contrairement à une réécriture au chargement, aucun octet n'est pris pour une
instruction sans avoir été exécuté. Les valeurs sont posées pour chaque fil qui exécute du code
natif (initialiseurs, `JNI_OnLoad`, chaque méthode native par `Runtime::set_native_thread_hook`) :
SELF pointe vers la zone du fil (dont chaque mot reprend un emplacement), le protecteur de pile est
une valeur aléatoire du processus (`rand_s`), comme bionic en copie une dans chaque fil. TLS ELF :
modèle général dynamique (celui des `.so` à partir de l'API 29) : `PT_TLS` devient un module,
`R_X86_64_DTPMOD64`/`DTPOFF64` sont appliquées, `__tls_get_addr` (exporté par les shims) alloue le
bloc d'un fil au premier accès. Les `.so` compilés pour une API antérieure à 29 emploient le TLS
émulé de compiler-rt, lié dans le `.so` lui-même, sur les clés `pthread` des shims. Restent : le
modèle initial-exec (`R_X86_64_TPOFF64`, refusé avec un message), les variables TLS d'une autre
bibliothèque, un accès `%fs` par registre ou à un déplacement négatif (signalé, la faute reste
fatale), et la validation sur un `.so` du NDK compilé par un tiers. Prouvé par les tests unitaires
`elf_tls_*` et l'e2e `process-native-lib` (`-fstack-protector-strong`, compteur `__thread`).
Fin de J8 le 12 décembre, d'après `linker_relocate.cpp` de bionic : variables TLS d'une autre
bibliothèque résolues dans sa portée ; modèle initial-exec refusé pour toute bibliothèque ouverte
par `dlopen`, avec le message de bionic (les accès `%fs` par registre ne viennent que de ce modèle).
Validation : le `libc++_shared.so` de GmsCore (microG), compilé par Google, se charge et les
exceptions C++ le traversent (`dl_iterate_phdr` ajouté aux shims) ; 84 symboles de libc lui
manquaient, ajoutés (locales, caractères larges, `sscanf`, répertoires, `rwlock`…). Commande
`anyandroid native load <apk|.so> [--call f]` pour mesurer un `.so` réel.

Fils natifs, sockets et `mmap` le 12 décembre (`runtime/bionic/pthread.cpp`, `net.cpp`, `mman.cpp`).
Un fil de `pthread_create` est un fil Windows dont la zone de fil de bionic est posée avant la
routine ; `pthread_t` pointe vers l'enregistrement du fil, comme `pthread_internal_t*`. Les sockets
sont des descripteurs du VFS, comme ceux de la libcore, avec qui ils partagent les conversions de
`common/linux_net.h` ; un `vfs::OpenFile` expose son socket Windows (`host_socket`), si bien que le
code natif lit et écrit aussi les sockets créés en Java, et les appels qui attendent ne prennent pas
le verrou global. `mmap` de fichier copie le contenu (pas de cache de pages partagé avec le VFS) ;
une projection partagée accessible en écriture est réécrite par `msync` et `munmap`. Écarts : aucun
signal n'est délivré, AF_UNIX et AF_NETLINK natifs refusés (EAFNOSUPPORT), pas de `SCM_RIGHTS`.

Signaux le 22 décembre (`runtime/bionic/signals.cpp`) : disposition de chaque signal (`sigaction`,
`SA_SIGINFO`, `SA_RESETHAND`, `SA_NODEFER`, masque du gestionnaire), masque et signaux en attente
par fil, délivrance au fil appelant avant le retour de l'appel (`raise`, `kill` ou `pthread_kill`
de lui-même) et à un autre fil par une APC utilisateur spéciale (`QueueUserAPC2`) qui l'interrompt
où qu'il s'exécute, comme un signal ; un signal bloqué reste en attente jusqu'au déblocage ou à
`sigwait`/`sigtimedwait` ; signal du processus au fil appelant, sinon à un fil qui ne le bloque
pas ; actions par défaut (fin du processus, code 128 + signal, ou ignoré pour `SIGCHLD`, `SIGCONT`,
`SIGURG`, `SIGWINCH` et les signaux d'arrêt) ; `abort` lance d'abord le gestionnaire de `SIGABRT`.
Preuve : test unitaire `bionic_signals` sur du code compilé pour Android (`libaa_posixtest.so`).
Écarts restants : pas de signal né d'une faute du processeur (`SIGSEGV`…), d'un autre processus ou
d'une minuterie (`timer_create`, `alarm`), pas de `sigaltstack`.

AF_UNIX natif le même jour : les sockets AF_UNIX de la libcore (émulées sur des sockets de la
boucle locale, nœuds de socket dans le VFS, noms abstraits, `SCM_RIGHTS` dans le processus) servent
aussi le code natif, par les crochets `bionic::UnixSockets` que le pont remplit
(`unix_socket_hooks`, `libcore_net.cpp`) : `socket`, `socketpair`, `bind`, `connect`, `listen`,
`accept`, `getsockname`/`getpeername` (`sockaddr_un` comme Linux les rend), `send*`/`recv*` et les
messages de contrôle `SCM_RIGHTS` (`MSG_CTRUNC` et descripteurs en trop fermés). Un descripteur
passe donc du code natif au code Java et inversement. Les crochets prennent le verrou global pour
le VFS et attendent sans lui. Preuve : e2e `process-native-lib`, « AF_UNIX : 0 » (paire, nom de
chemin, nom abstrait et expéditeur nommé automatiquement, descripteur de fichier passé et relu,
enregistrements `SOCK_SEQPACKET` et `MSG_TRUNC`, `SO_TYPE` et `SO_PEERCRED` : l'identité du
processus une fois connecté, pid 0 et les identifiants de débordement sinon, comme Linux). Écarts :
pas de `SCM_CREDENTIALS` côté natif, pas de passage entre processus, AF_NETLINK toujours refusé.

- **G4-J1** : Parseur ELF-64 et validation de structure (`elf_types.h`, `elf_reader.h`/`.cpp`).
- **G4-J2** : Projection mémoire et gestion des segments `PT_LOAD` (`elf_image.h`/`.cpp`).
- **G4-J3** : Moteur de réallocations dynamiques x86_64 (`elf_reloc.h`/`.cpp`).
- **G4-J4** : Résolution de symboles (`DT_GNU_HASH`/`DT_HASH`), `DT_NEEDED` et initialiseurs.
- **G4-J5** : Couche de shims Bionic System V (`liblog`, `libm`, `libdl`, `libc`).
- **G4-J6** : Intégration JNI (`Runtime.nativeLoad`, `JNI_OnLoad`, résolution dynamique).
- **G4-J7** : Extraction et chargement depuis l'APK (`lib/x86_64/*.so`) et `PathClassLoader`.
- **G4-J8** : Durcissement, gestionnaire d'exceptions VEH et validation sur un APK NDK réel.

## Alternatives écartées

- **Délégation totale au linker64/bionic d'AOSP avec déroutement de syscalls (`syscall` → `ud2` / trampoline)** :
  Approche explorée par ANDROWIN. Écartée pour AnyAndroid car elle brise la portabilité MinGW/GCC
  (nécessite des trampolines assembleur spécifiques MSVC), expose l'hôte à l'écrasement silencieux
  du TEB Windows via `%gs` (l'invité partage tout l'espace d'adressage), et contourne le VFS
  d'AnyAndroid.
- **Émulation CPU (QEMU / Box64 / FEX)** :
  Inutile et contre-productif pour les binaires x86_64 sur hôte x86_64 : introduirait une perte de
  performances de 5× à 10× et une complexité de dépendances disproportionnée.
- **Chargement par `LoadLibrary` Win32** :
  Impossible : les bibliothèques Android sont au format ELF-64 et ciblent la convention d'appel
  System V AMD64 et la bionic libc, alors que Windows n'accepte que le format PE/COFF et la Win64 ABI.

## Conséquences

- Aucune régression sur le code Dalvik, libcore et framework existant (G1, G2, G3).
- Architecture modulaire testable en mémoire avec des tests unitaires rapides et autonomes.
- Préparation de l'écosystème pour l'exécution d'applications NDK réelles et, à terme, de microG / GApps.
