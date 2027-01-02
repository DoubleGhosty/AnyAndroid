# AnyAndroid for Windows

![Avancement AnyAndroid](docs/badge-overall.svg)
![Pont Framework](docs/badge-bridge.svg)
![Natives Libcore](docs/badge-libcore.svg)

**Lancer des applications Android sous Windows, comme des programmes Windows ordinaires.**
Pas d'émulateur, pas de machine virtuelle, pas de Linux caché : AnyAndroid lit l'APK et exécute
directement son code, avec le vrai framework d'Android 17.

> **Avancement : ≈ 91 % vers « Android natif sur Windows »** · détail dans
> [docs/STATUS.md](docs/STATUS.md).
>
> **Prototype de recherche.** Plusieurs applications d'Android 17 fonctionnent déjà, mais
> beaucoup d'autres non. Ce n'est pas encore un outil pour le grand public.

## Ce que ça sait faire aujourd'hui

- **Les applications d'Android 17 d'origine** : l'Horloge (alarmes, chronomètre, minuteur qui
  sonne), les Contacts, le Téléphone, les Messages, l'Agenda, une partie des Paramètres…
  s'affichent et répondent à la souris et au clavier.
- **Un vrai compte Google** dans [microG](https://microg.org/) (l'alternative libre aux services
  Google) : connexion par la page de Google, enregistrement de l'appareil, connexion des
  notifications push (Cloud Messaging).
- **De vraies applications Google**, avec l'image de Google et ses Play Services : le Play Store installe des
  applications, Gmail montre les messages ; sans compte, Google Maps affiche sa carte et cherche un lieu, YouTube cherche
  et lit une vidéo. Une application reçoit un message Firebase. Essais faits à la main : tout n'y marche pas.
- **Les pages web dans les applications** (`WebView`), rendues par le moteur Edge de Windows.
- **Le code natif x86_64** des applications (bibliothèques `.so`), le son, les bases SQLite, le
  réseau et HTTPS, les fichiers, les notifications, les alarmes, la rotation de l'écran.

Le code natif **ARM64 seulement** (la plupart des jeux et beaucoup d'applications du Play Store)
tourne par traduction (option `AA_ARM64`) : la lecture de PDF MuPDF, dont le code natif n'existe
qu'en ARM, ouvre et affiche un document ; d'autres applications de ce type restent à essayer.

Ce qui ne marche pas encore : Vulkan, une partie des vrais Google Play Services, les vérifications
d'intégrité des applications bancaires. L'OpenGL ES fonctionne dans nos exemples et dans la galerie de photos
d'Android, mais aucun vrai jeu n'a encore été essayé. Voir [Limites](#limites).

## Comment ça marche

Une application Android, c'est surtout du bytecode Java (fichiers DEX) qui appelle le framework
d'Android. AnyAndroid fournit tout ce qu'il y a autour, sous Windows :

```
   votre APK
      │
      ▼
 ┌──────────────────────────────────────────────────────────────┐
 │  machine virtuelle Dalvik d'AnyAndroid (interprète le DEX)   │
 │  ─ le vrai framework d'Android 17 (framework.jar, libcore),  │
 │    pris dans une image système officielle de Google          │
 │  ─ les services système d'Android, réécrits pour Windows     │
 │    (paquets, activités, fenêtres, comptes, réseau, alarmes…) │
 │  ─ le dessin par Skia, le texte par FreeType et HarfBuzz,    │
 │    comme sur un téléphone                                    │
 │  ─ un chargeur des bibliothèques natives .so (x86_64)        │
 └──────────────────────────────────────────────────────────────┘
      │
      ▼
 une fenêtre Windows (souris, écran tactile, clavier, Échap = retour)
```

Le code d'Android n'est jamais copié dans ce dépôt : il est lu au lancement depuis une image
système officielle que vous téléchargez vous-même (voir plus bas).

## Démarrage rapide

### 1. Installer les outils

Il faut Windows 10 ou 11 en 64 bits, et [MSYS2](https://www.msys2.org/). Dans le terminal
« MSYS2 UCRT64 », installez le compilateur et les outils :

```bash
pacman -S --needed git unzip mingw-w64-ucrt-x86_64-gcc mingw-w64-ucrt-x86_64-libquadmath mingw-w64-ucrt-x86_64-cmake mingw-w64-ucrt-x86_64-ninja mingw-w64-ucrt-x86_64-clang mingw-w64-ucrt-x86_64-lld mingw-w64-ucrt-x86_64-python
```

Pour lancer de vraies applications d'Android (étape 4), il faut aussi un JDK 17 ou plus récent,
par exemple [Eclipse Temurin](https://adoptium.net/).

### 2. Construire

```bash
git clone https://github.com/DoubleGhosty/AnyAndroid.git
```

```bash
cd AnyAndroid
```

```bash
cmake -S . -B build -G Ninja
```

```bash
cmake --build build
```

Le programme produit est `build/apps/cli/anyandroid.exe`.

### 3. Essayer les exemples (sans rien télécharger)

Le projet contient de petites applications de démonstration, construites avec lui :

```bash
build/apps/cli/anyandroid.exe run build/samples/two-screens.apk
```

Une fenêtre s'ouvre avec une application à deux écrans. Pour regarder un APK sans l'exécuter :

```bash
build/apps/cli/anyandroid.exe inspect build/samples/basic-activity.apk
```

### 4. Lancer une vraie application d'Android 17

Les vraies applications ont besoin du framework d'Android. Le script suivant télécharge l'image
système officielle d'Android 17 (GSI x86_64, en acceptant la licence GSI de Google), vérifie ses
empreintes, en extrait le framework, et prépare l'outil qui compile la partie Java d'AnyAndroid.
Tout reste hors du dépôt, ici dans `C:/aosp` :

```bash
tools/fetch-android-inputs.sh C:/aosp --r8
```

Reconfigurez ensuite le projet avec ces fichiers, puis reconstruisez :

```bash
cmake -S . -B build -DAA_LIBCORE_DIR=C:/aosp/libcore17 -DAA_SYSTEM_IMAGE=C:/aosp/aosp17/system.img -DAA_R8_JAR=C:/aosp/tools/r8-9.5.23.jar
```

```bash
cmake --build build
```

Extrayez une application de l'image, par exemple l'Horloge :

```bash
build/apps/cli/anyandroid.exe image cat C:/aosp/aosp17/system.img /system/product/app/DeskClock/DeskClock.apk --output DeskClock.apk
```

Et lancez-la dans une fenêtre :

```bash
build/apps/cli/anyandroid.exe exec --bootclasspath C:/aosp/libcore17 --system-image C:/aosp/aosp17/system.img --window DeskClock.apk aa.host.ProcessLauncher com.android.deskclock
```

Les données de l'application (alarmes, réglages) sont gardées dans `C:/aosp/appdata`. Pour voir
les autres applications de l'image :

```bash
build/apps/cli/anyandroid.exe image ls C:/aosp/aosp17/system.img /system/product/app
```

### 5. Facultatif : microG et les pages web

```bash
tools/fetch-android-inputs.sh C:/aosp --microg --webview2
```

Avant de lancer une application qui affiche des pages web, définissez la variable
d'environnement `AA_WEBVIEW2_LOADER` vers `C:/aosp/tools/webview2/WebView2Loader.dll` (le moteur
WebView2 lui-même est déjà installé avec Windows 11). Lancez microG (GmsCore) comme l'Horloge,
avec son APK téléchargé dans `C:/aosp/microg` et le paquet `com.google.android.gms`.

## Commandes utiles

| Commande | Ce qu'elle fait |
|---|---|
| `anyandroid run <apk>` | lance une application simple dans une fenêtre (mode autonome, sans image système) |
| `anyandroid exec ... --window <apk> aa.host.ProcessLauncher <paquet>` | lance une application sur le vrai framework d'Android |
| `anyandroid inspect <apk>` | décrit un APK (manifeste, code, API utilisées, verdict) sans l'exécuter |
| `anyandroid gaps <apk>` | mesure ce qui manque à AnyAndroid pour un APK donné |
| `anyandroid image ls` / `image cat` | parcourt une image système Android et en extrait des fichiers |
| `anyandroid help` | toutes les commandes et options |

Dans une fenêtre : clic = toucher, clic droit et survol = souris, molette = défilement, Ctrl + molette = zoom,
Échap = bouton Retour. L'application prend la
langue et le fuseau horaire de Windows ; `--locale fr-CA` et `--timezone America/Montreal` en choisissent
d'autres. Avant d'exécuter
le code d'un APK, `run` demande une confirmation.

## Limites

- **Code natif ARM64 par traduction, à ses débuts** (option `AA_ARM64`, [ADR-013](docs/adr/ADR-013-bibliotheques-arm64.md)) :
  plus lent que le code x86_64, et quelques cas manquent encore (`setjmp`, structures passées par
  valeur de plus de 16 octets, exceptions C++ qui traversent l'hôte). Le code ARM 32 bits ne tourne
  pas.
- **OpenGL ES 1 à 3.0 seulement**, sur le pilote de la carte graphique : pas de Vulkan, et aucun vrai jeu
  essayé. Les fenêtres et les boutons sont toujours dessinés par le processeur.
- **Services système partiels** : chaque appel manquant est consigné, et beaucoup d'applications
  rencontrent encore un manque.
- **Vrais Google Play Services à leurs débuts** : microG fonctionne (connexion à un compte Google,
  Cloud Messaging) ; avec le GmsCore de Google tiré d'une image GMS, le vrai Play Store se
  connecte à un compte Google et installe des applications ; mises à jour, désinstallation depuis le
  magasin et achats n'ont pas été essayés.
- **Plus lent qu'un téléphone** : le bytecode est interprété (pas de compilation à la volée).

## Avancement

| Étape | Contenu | État |
|---|---|---|
| G0 | Mesurer ce qui manque, sur de vrais APK | terminée |
| G1 | La machine virtuelle : fils, mémoire, réflexion, JNI | terminée |
| G2 | La vraie bibliothèque Java d'Android (libcore) | terminée |
| G3 | Le vrai framework : activités, fenêtres, dessin, texte, son | terminée |
| G4 | Le code natif des applications (`.so`) | 95 % |
| G5 | Les services Google : microG, puis les GApps | 77 % |

Chaque avancée est prouvée par des tests automatiques sur les vraies applications d'Android ; le
détail, jour après jour, est dans [docs/STATUS.md](docs/STATUS.md).

## Pour les contributeurs

- Lancer les tests : `ctest --test-dir build --output-on-failure` (les tests sur les applications
  d'Android ne tournent que si l'image système est configurée, étape 4).
- [CONTRIBUTING.md](CONTRIBUTING.md) : règles du projet.
- Les décisions d'architecture (ADR) : [architecture](docs/adr/ADR-001-architecture-runtime.md),
  [objectif GApps](docs/adr/ADR-002-objectif-gapps.md),
  [machine virtuelle](docs/adr/ADR-003-runtime-threads-gc-jni.md),
  [libcore](docs/adr/ADR-004-libcore-aosp.md),
  [fichiers](docs/adr/ADR-005-systeme-de-fichiers-virtuel.md),
  [démarrage des applications](docs/adr/ADR-006-demarrage-applications.md),
  [texte](docs/adr/ADR-007-moteur-de-texte.md), [dessin](docs/adr/ADR-008-moteur-2d.md),
  [code natif](docs/adr/ADR-009-couche-native-elf.md),
  [WebView](docs/adr/ADR-010-webview-sur-webview2.md).
- [Matrice des API](docs/compatibility/api-matrix.md), [modèle de menace](docs/security/threat-model.md),
  [SECURITY.md](SECURITY.md).

Le code est organisé ainsi :

```
apps/cli/                 le programme anyandroid
runtime/dex-engine/       la machine virtuelle (DEX, interpréteur, fils, mémoire, JNI)
runtime/framework-bridge/ les fonctions natives du framework et de la libcore
runtime/android-host/     les services système d'Android, en Java
runtime/elf/, bionic/     le chargeur des bibliothèques .so et leur libc
runtime/vfs/, image/      le système de fichiers d'Android et la lecture des images système
runtime/webview/          la WebView sur WebView2
backends/                 la fenêtre Windows et le mode sans fenêtre des tests
samples/                  les applications de démonstration
tests/                    tests unitaires et de bout en bout
docs/                     état d'avancement, décisions, compatibilité
```

## Composants tiers

Repris sans modification dans `runtime/third_party`, chacun avec sa licence :
[WebView2](runtime/third_party/webview2/README.md) (en-tête, Microsoft, type BSD ; le chargeur
reste hors du dépôt), [miniz](runtime/third_party/miniz/README.md) (MIT),
[FreeType](runtime/third_party/freetype/README.md) (FTL),
[HarfBuzz](runtime/third_party/harfbuzz/README.md) (Old MIT),
[Skia](runtime/third_party/skia/README.md) (BSD), [libwebp](runtime/third_party/libwebp/README.md)
(BSD), [Wuffs](runtime/third_party/wuffs/README.md) (Apache 2.0), [SQLite](runtime/third_party/sqlite/README.md)
(domaine public), [Expat](runtime/third_party/expat/README.md) (MIT),
[Tremolo](runtime/third_party/tremolo/README.md) (BSD),
le [résolveur DNS de bionic](runtime/third_party/bionic-dns/README.md) (ISC, BSD),
[mp3dec](runtime/third_party/mp3dec/README.md) (Apache 2.0),
les [caractères fréquents](runtime/third_party/frequent-characters/README.md) du détecteur d'encodages d'AOSP
(Apache 2.0, mis en forme),
les [sons du téléphone](runtime/third_party/tone-tables/README.md) d'AOSP (Apache 2.0, mis en forme),
[libopus](runtime/third_party/libopus/README.md) (BSD), [libvpx](runtime/third_party/libvpx/README.md) (BSD),
[dav1d](runtime/third_party/libdav1d/README.md) (BSD), [libhevc](runtime/third_party/libhevc/README.md) (Apache 2.0),
[m4v_h263](runtime/third_party/libm4vh263/README.md) (Apache 2.0),
[opencore-amr](runtime/third_party/opencore-amr/README.md) (Apache 2.0),
[BoringSSL](runtime/third_party/boringssl/README.md) (Apache 2.0, OpenSSL, ISC) et
[conscrypt](runtime/third_party/conscrypt/README.md) (Apache 2.0), et pour l'option `AA_ARM64`
[dynarmic](runtime/third_party/dynarmic/README.aa.md) (0BSD, avec fmt, mcl, tsl-robin-map, xbyak,
Zycore et Zydis) et les en-têtes de [Boost](runtime/third_party/boost/README.md) (Boost 1.0). Les versions et sources
exactes sont dans le README de chacun.

## Licence et marques

Licence du projet **à décider** (Apache-2.0 envisagée). Android est une marque de Google LLC et
Windows une marque de Microsoft. AnyAndroid n'est affilié à aucune de ces sociétés ni certifié par
elles. Le dépôt ne contient et ne distribue aucun binaire propriétaire : les fichiers d'Android sont
téléchargés par chacun depuis les sources officielles.
