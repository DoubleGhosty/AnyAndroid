# AnyAndroid for Windows

![Avancement AnyAndroid](docs/badge-overall.svg)
![Pont Framework](docs/badge-bridge.svg)
![Natives Libcore](docs/badge-libcore.svg)

Couche de compatibilité qui exécute des applications Android (bytecode DEX) **comme des processus
Windows**, sans machine virtuelle, sans hyperviseur et sans noyau Linux invité.

> **Avancement : ≈ 76 % vers « Android natif sur Windows »** · dernière campagne de tests
> rapportée : [24 octobre 2026](docs/reports/tests-2026-10-24.md) ; le 10 décembre 2026, `ctest`
> complet passe sous Windows 11 natif (61 suites, 204 tests unitaires) et G2 est terminée
> 📊 Détail des jalons et carte complète dans [docs/STATUS.md](docs/STATUS.md) · [Données brutes](docs/progress.json).
>
> **Statut : prototype de recherche.** La preuve de concept de l'annexe A du cadrage fonctionne :
> des APK de démonstration s'ouvrent dans une vraie fenêtre Windows. L'objectif prioritaire est
> désormais de faire fonctionner les **GApps** : voir [ADR-002](docs/adr/ADR-002-objectif-gapps.md).
> Ce n'est **pas** une alternative à Android ni à WSA : seul le sous-ensemble documenté dans la
> [matrice des API](docs/compatibility/api-matrix.md) est pris en charge.

## Ce qui fonctionne (vérifié par les tests)

- **Analyse statique d'APK** (`inspect`) sans exécution de code : ZIP durci (bombes, chevauchements,
  doublons, traversée de chemins), manifeste binaire, DEX 035 à 040, multi-DEX, bibliothèques
  natives ELF, signature v1/v2, APK éclatés et bundles `.apks`/`.xapk`, API de la plateforme
  utilisées avec leur statut, verdict de compatibilité.
- **Interpréteur Dalvik** : jeu d'instructions complet (`invoke-polymorphic`, `invoke-custom` et
  les constantes `const-method-handle`/`const-method-type` comprises, portés d'ART), exceptions, héritage et interfaces, initialisation des classes, vérification structurelle du
  bytecode, limites de pile, d'objets et d'instructions.
- **Runtime G1** ([ADR-003](docs/adr/ADR-003-runtime-threads-gc-jni.md)) :
  - vrais threads Windows (`Thread`, `synchronized`, `wait`/`notify`, `sleep`, `join`, `interrupt`)
    sous un verrou global ;
  - ramasse-miettes mark-sweep avec poignées générationnelles et `WeakReference` ;
  - réflexion `java.lang.reflect` (`InvocationTargetException` complète : cause, message, pile) ;
  - **JNI 1.6** en convention System V, prêt pour les bibliothèques Android x86_64 ;
  - profil d'exécution par méthode (`exec --profile`), sans coût quand il est désactivé.
- **Pont framework** (140 classes, 977 membres, dont 879 pris en charge : `anyandroid compat`) : `java.lang`, `ArrayList`, `HashMap`,
  `Activity`, `Intent`, `Bundle`, `Log`, `Handler`, `View`, `LinearLayout`, `TextView`, `Button`,
  `EditText`, `Toast`… Toute API absente échoue explicitement et est consignée.
- **Ressources des applications** : `resources.arsc` de l'APK lu comme AssetManager2 (langue de
  Windows ou `--locale`), `getString`/`getText`/`getColor`/`getDimension…`, `setText(int)`,
  `Toast.makeText(…, int, …)`, titre `@string/` du manifeste, et **mises en page XML gonflées** par
  `LayoutInflater` (`setContentView(R.layout.x)`, `<include>`, `<merge>`, `android:onClick`).
- **Cycle de vie Android** : pile d'activités, ordre des rappels conforme, `startActivity` avec
  extras, `finish`, bouton Retour, plantage avec trace de pile.
- **Bibliothèques natives x86_64** (G4, [ADR-009](docs/adr/ADR-009-couche-native-elf.md)) : chargeur
  ELF et shims bionic (`libc`, `libm`, `libdl`, `liblog`) ; `System.loadLibrary` charge les `.so`
  de l'APK, appelle `JNI_OnLoad` et lie les méthodes `native` à leurs symboles `Java_`, comme ART
  (e2e `process-native-lib`) ; protecteur de pile et emplacements `%fs` de bionic (instructions
  corrigées vers le TEB à leur première faute), TLS ELF par `__tls_get_addr` ; le vrai
  `libc++_shared.so` du NDK se charge et les exceptions C++ le traversent ; fils natifs
  (`pthread_create`), sockets sur Winsock, `poll`, `mmap` (le conscrypt de GmsCore se charge).
- **Fenêtre Win32 native** (contrôles standard, DPI par écran, toasts, Échap/Alt+← = Retour) et
  **mode headless scriptable** pour les tests.
- **Analyse d'écart** (`gaps`) pour mesurer ce qui manque aux GApps sur de vrais APK.
- **G2 atteint** ([ADR-004](docs/adr/ADR-004-libcore-aosp.md)) : des programmes Java s'exécutent
  sur la **vraie libcore d'Android 17**, extraite d'une image système officielle (`image` : formats
  sparse, super, ext4, EROFS compressé, APEX, DEX 041). En mode libcore (`exec --bootclasspath`), le
  bytecode d'AOSP remplace le pont pour `java.*` ; ses méthodes natives sont implémentées pour
  Windows (`libcore natives` mesure la couverture, `--orphans` les liaisons qui ne servent à
  rien), avec `invoke-polymorphic` (`VarHandle`, et `MethodHandle` porté d'ART : `invokeExact`
  exact, `invoke` par `asType` et les transformateurs de libcore), les chaînes compactes d'ART et
  les jeux de caractères standards. La réflexion passe par les vraies classes de libcore et les
  natives d'ART, les annotations par `AnnotationFactory` (valeurs par défaut, `toString`), les
  classes proxy par `Proxy.generateProxy` (vérifié par l'e2e `host-libcore`). Collections, `Formatter`,
  `java.util.concurrent`, exceptions et **fichiers** (NIO.2 et `FileChannel` compris)
  fonctionnent : un système de fichiers virtuel
  ([ADR-005](docs/adr/ADR-005-systeme-de-fichiers-virtuel.md)) sert `/system` et `/apex` depuis
  l'image système en lecture seule, et `/data` depuis un bac à sable.
  `java.util.zip` repose sur miniz intégré ; la **cryptographie et TLS** sur le vrai code natif de
  conscrypt et BoringSSL (condensés, MAC, AES, ChaCha20, RSA, ECDSA, ECDH, X.509, TLS 1.3 par
  `SSLEngine` et sockets, **HTTPS** avec `HttpsURLConnection` : e2e `host-crypto`) ; le **réseau** (sockets TCP/UDP, résolution de noms, NIO
  réseau avec sélecteur et canaux asynchrones) sur Winsock, **AF_UNIX** (flux, datagrammes,
  `SOCK_SEQPACKET`, `SCM_RIGHTS`) et les **liens symboliques** du bac à sable (e2e `host-net`,
  `host-nio`, `host-libcore`) ; 970 des 1035 natives de la libcore sont liées, 33 manquent (piles d'appels avec fichier et ligne, `StackWalker`) ; `Unsafe`, `libcore.io.Memory`, les `ByteBuffer` directs et
  `mmap` sur une mémoire native émulée (adresses étiquetées vérifiées à chaque accès, budget global).
  Côté `framework.jar`, `Resources.getSystem()` lit le vrai `framework-res.apk` de l'image.
- **Démarrage d'applications par le vrai framework** ([ADR-006](docs/adr/ADR-006-demarrage-applications.md),
  en cours) : vrais `PathClassLoader` sur l'APK, services système locaux (`package` par le vrai
  `PackageParser`, `activity`, `window`, `display`, `permissionmgr`, réglages persistés) et
  `java.util.regex` sur un moteur compatible ICU. Le vrai `ActivityThread` démarre l'application
  par ses propres gestionnaires (`bindApplication`, `LaunchActivityItem`, `ResumeActivityItem`) :
  `onCreate`, `onStart`, `onResume`, puis fenêtre logique (`addToDisplayAsUser`), vsync à 60 Hz,
  mesure et mise en page des vues, et **première image dessinée** par le vrai framework avec le
  Skia d'Android 17 ([ADR-008](docs/adr/ADR-008-moteur-2d.md)) : barre d'action, bouton Material,
  texte (`exec --frame-out` l'écrit en PNG, `image probe` en lit les pixels).
- **Une vraie application d'Android 17 utilisable** (J10, en cours) : **DeskClock**, extraite de la
  GSI, s'affiche et répond aux touchers (liste des alarmes lue dans **SQLite**, création et
  dépliage d'une alarme, chronomètre, minuteur qui expire : alarme livrée, service au premier plan
  et sa notification), le tout prouvé par des e2e `process-deskclock-*`. Les **diffusions**
  (récepteurs enregistrés et du manifeste, ordonnées, collantes, `PendingIntent`) sont en place
  (e2e `process-broadcast`).
- **microG** (G5, démarré) : service `account`, port réduit d'`AccountManagerService` (bases
  `accounts_ce.db`/`accounts_de.db`, authentificateurs du manifeste, visibilité des comptes,
  sessions qui lient et appellent l'authentificateur : `getAuthToken`, `removeAccount`… ; e2e
  `host-services` et `process-accounts`), **services liés** (`bindService`, e2e `process-bind`) et
  services `appops`, `connectivity`, `jobscheduler`, `location`, `deviceidle` (e2e `host-services`). GmsCore de microG affiche ses réglages et sa section « Google Accounts », et le
  Play Store de microG démarre (vérifié à la main, voir [STATUS.md](docs/STATUS.md#microg-g5-démarré-le-9-décembre)).

## Avancement récent

| Jalon (ADR-006) | État |
|---|---|
| J0-J2 — outillage Java/D8, `ServiceManager` local, vrais chargeurs de classes | fait |
| J3 — services système v1 | en cours (chaque appel manquant est tracé) : `package`, `activity` (services, diffusions, `PendingIntent`, fournisseurs), `alarm`, `notification`, `content`, `settings`, `account`, `appops`, `connectivity`, `jobscheduler`, `location`, `deviceidle`, `legacy_permission`, `crossprofileapps`, `uimode`… |
| J4 — `Application` et activité jusqu'à `onResume`, en direct | fait |
| J5 — démarrage par les vrais gestionnaires d'`ActivityThread`, fenêtre logique | atteint : jusqu'à la première image publiée (test e2e `process-launch`) |
| J6 — texte (FreeType + HarfBuzz, logique de minikin) | fait pour l'exemple : mesure (`Paint`), `MeasuredText`, coupure (`LineBreaker`), dessin ; `TextRunShaper` et `PositionedGlyphs` ajoutés, pas encore exercés par une vraie application |
| J7 — moteur 2D logiciel (dessin des vues dans la `Surface`) | fait pour l'exemple (image vérifiée au pixel) : `SkiaCanvas` de HWUI sur le Skia d'AOSP, effets des `Paint` ; rotations 3D de `RenderNode`, `drawGlyphs` et AGSL ajoutés, pas encore exercés par une vraie application |
| J8 — fenêtre Win32 et entrées | fait : `exec --window` montre l'écran ; la souris et le clavier passent par un répartiteur d'entrées fidèle à InputDispatcher jusqu'au vrai framework (deux clics changent le libellé, BACK passe la tâche en arrière-plan comme Android 12+ : tests `process-input` et `process-back`) |
| J9 — navigation, cycle de vie complet, toasts et dialogues | **fait** : toasts (service `notification` fidèle à NotificationManagerService, `ToastPresenter` du framework ; tests `process-toast` et `process-toast-end`) ; **navigation entre activités faite** (`startActivity`, `finish`, BACK, cycle de vie dans l'ordre d'Android ; tests `process-nav` et `process-nav-back`) ; fenêtres composées comme sur un téléphone (cadres par le `WindowLayout` du framework, une couche par fenêtre, arbre de couches façon SurfaceFlinger) ; **dialogues** (`AlertDialog` du framework, voile de `Dimmer`, clic, annulation par BACK, retour du focus ; tests `process-dialog`, `process-dialog-answer` et `process-dialog-back`) |
| J10 — une vraie application AOSP affichée et utilisable | **en cours** : DeskClock s'affiche et s'utilise (alarmes, chronomètre, minuteur ; e2e `process-deskclock-*`) ; `startActivityForResult`, modes de lancement et `PendingIntent` d'activité faits (e2e `process-result`, `process-launchmode`, `process-pending`), menus (`process-menu`), rotation (`process-rotation`), plusieurs tâches (`process-tasks`) ; `BATTERY_CHANGED` et `TIME_TICK` émis par le système ; son : `AudioTrack` sur un mélangeur à la AudioFlinger et `MediaPlayer` (WAV, Ogg Vorbis, MP3) et `SoundPool` (`process-sound`), la sonnerie de DeskClock joue à l'expiration d'un minuteur |
| G5 — microG | **démarré** : service `account` et sessions d'authentificateur (e2e `host-services`, `process-accounts`), services liés (e2e `process-bind`) ; services `appops`, `connectivity`, `jobscheduler`, `location`, `deviceidle` (e2e `host-services`) ; `getPermissionInfo`, `legacy_permission`, `crossprofileapps`, `uimode`, `netstats` (e2e `host-netstats`) ; exécution des tâches de `jobscheduler` (e2e `process-jobs`) ; réglages, « Google Accounts » et Self-Check complet de GmsCore affichés (e2e `process-microg-settings`, `process-microg-accounts`) ; `WebView` sur WebView2 (ADR-010, e2e `process-webview-page`, `process-webview-input`, `process-microg-login`) ; réseau Ethernet du service `connectivity` (e2e `host-platform`) ; page de connexion de Google affichée dans microG (à la main) ; reste : la création du compte après la connexion |

## Limites actuelles

Ressources limitées en mode pont (chaînes, couleurs, dimensions, entiers, booléens et mises en page :
pas d'images, de styles, de thèmes ni de tableaux), bibliothèques natives limitées aux `.so`
x86_64 (pas encore de signaux, d'AF_UNIX natif ni de `.so` ARM : G4), `WebView` rendue par WebView2 de Windows (Edge) et non par le Chromium de l'image (ADR-010), pas
encore de connexion à un compte Google dans microG, Binder local seulement (pas de transactions entre processus) et
services système encore partiels, annotations limitées aux annotations système (classes
internes), pas de parallélisme du code Java (verrou global), rendu limité aux contrôles standard
en mode pont, un seul processus (les fournisseurs des paquets système, ContactsProvider ou
CalendarProvider, y tournent avec leur propre uid ; pas encore les activités d'autres paquets, et
une seule classe par nom dans le processus). L'ADR-002 détaille le chemin vers les GApps.

## Construire

Prérequis : Windows 10/11 x64, CMake ≥ 3.21, Ninja et un compilateur C++20. Le projet est testé avec
MinGW-w64 GCC 15 (UCRT). MSVC n'a pas encore été testé. Les tests du chargeur ELF compilent des
bibliothèques Android x86_64 avec clang et lld (paquets MSYS2 `mingw-w64-ucrt-x86_64-clang` et
`mingw-w64-ucrt-x86_64-lld`, sans NDK).

```bash
cmake -S . -B build -G Ninja
```

```bash
cmake --build build
```

```bash
ctest --test-dir build --output-on-failure
```

Facultatif : avec un JDK ≥ 17 et le jar de R8 (`tools/fetch-android-inputs.sh <dossier> --r8`),
`-DAA_R8_JAR=<dossier>/tools/r8-9.5.23.jar` construit aussi le code d'hôte Java
(`runtime/android-host`, [ADR-006](docs/adr/ADR-006-demarrage-applications.md)).

Le build reconstruit les APK de démonstration depuis leurs sources texte (`samples/`, smali +
manifeste) avec l'outil `apkgen` : aucun SDK Android n'est nécessaire.

## Utiliser

```bash
build/apps/cli/anyandroid.exe inspect build/samples/basic-activity.apk
```

```bash
build/apps/cli/anyandroid.exe run build/samples/two-screens.apk
```

```bash
build/apps/cli/anyandroid.exe exec build/samples/hello-dex.apk com.anyandroid.samples.hello.Hello
```

```bash
build/apps/cli/anyandroid.exe exec build/samples/threads-demo.apk com.anyandroid.samples.threads.Main
```

```bash
build/apps/cli/anyandroid.exe gaps chemin/vers/vos-gapps.apks --markdown --output rapport-gapps.md
```

Libcore d'AOSP (G2) : extraire le chemin de classes d'amorçage d'une image système **hors du
dépôt** (les fichiers extraits ne doivent pas être redistribués), puis l'utiliser :

```bash
build/apps/cli/anyandroid.exe image bootclasspath chemin/vers/system.img --output C:/aosp/libcore
```

```bash
build/apps/cli/anyandroid.exe libcore natives --bootclasspath C:/aosp/libcore --libcore-only
```

```bash
build/apps/cli/anyandroid.exe exec --bootclasspath C:/aosp/libcore --libcore-only build/samples/hello-dex.apk com.anyandroid.samples.hello.Hello
```

Avec l'arborescence servie depuis l'image système et un bac à sable choisi :

```bash
build/apps/cli/anyandroid.exe exec --bootclasspath C:/aosp/libcore --libcore-only --system-image C:/aosp/system.img --data-dir C:/aosp/appdata build/samples/libcore-demo.apk com.anyandroid.samples.libcore.Main
```

`run` demande une confirmation avant d'exécuter le code d'un APK (`--yes` pour l'automatiser) et
refuse les APK jugés incompatibles (`--force` pour passer outre). `anyandroid help` liste toutes les
options.

| Code de sortie | Signification |
|---|---|
| 0 | succès |
| 1 | l'application a planté ou le programme a échoué |
| 2 | ligne de commande invalide ou fichier illisible |
| 3 | commande prévue mais pas encore implémentée |
| 4 | APK incompatible : lancement refusé |
| 5 | lancement non confirmé |

## Organisation du dépôt

```
apps/cli/                 CLI anyandroid (inspect, run, exec, compat, gaps, image, libcore)
runtime/common/           octets bornés, journaux JSONL, JSON, hachages, UTF-8/16
runtime/apk-inspector/    ZIP, inflate, AXML, manifeste, ELF, analyse du code
runtime/image/            images Android : sparse, super, ext4, EROFS/LZ4, APEX, chemin d'amorçage
runtime/vfs/              système de fichiers virtuel du processus Android (montages, bac à sable)
runtime/dex-engine/       format DEX, opcodes, vérification, runtime, interpréteur, classes de base
runtime/elf/              chargeur ELF-64 x86_64 des bibliothèques .so (G4, ADR-009)
runtime/bionic/           shims libc, libm, libdl et liblog des bibliothèques .so (G4-J5)
runtime/webview/          WebView de l'application sur WebView2 de Windows (G5, ADR-010)
runtime/framework-bridge/ API Java/Android implémentées en natif (registre à statuts)
runtime/lifecycle/        hôte d'application et cycle de vie des activités
runtime/compat/           verdict de compatibilité, matrice des API, analyse d'écart
runtime/third_party/      code tiers repris sans modification (miniz, FreeType, HarfBuzz, Skia, SQLite, Expat, Tremolo, mp3dec, BoringSSL, conscrypt : « Composants tiers »)
backends/windows/         fenêtre Win32 ; backends/headless/ : backend scriptable
tools/apkgen/             assembleur smali, compilateur AXML et res/ (resources.arsc), écriture ZIP/DEX
samples/                  APK de démonstration (sources smali, code Java équivalent en commentaire)
tests/                    tests unitaires, de bout en bout (sorties de référence) et fuzzing
docs/                     ADR, matrice des API, modèle de menace
```

## Documentation

- [ADR-001 — Architecture du MVP](docs/adr/ADR-001-architecture-runtime.md)
- [ADR-002 — Objectif GApps](docs/adr/ADR-002-objectif-gapps.md)
- [ADR-003 — Threads, ramasse-miettes, réflexion et JNI](docs/adr/ADR-003-runtime-threads-gc-jni.md)
- [ADR-004 — La libcore d'AOSP sur la VM (G2)](docs/adr/ADR-004-libcore-aosp.md)
- [ADR-005 — Système de fichiers virtuel](docs/adr/ADR-005-systeme-de-fichiers-virtuel.md)
- [ADR-006 — Démarrage des applications par le vrai framework](docs/adr/ADR-006-demarrage-applications.md)
- [ADR-007 — Moteur de texte](docs/adr/ADR-007-moteur-de-texte.md)
- [ADR-008 — Moteur 2D](docs/adr/ADR-008-moteur-2d.md)
- [ADR-010 — WebView sur WebView2](docs/adr/ADR-010-webview-sur-webview2.md)
- [Matrice des API](docs/compatibility/api-matrix.md) (générée par `anyandroid compat --markdown`)
- [Modèle de menace](docs/security/threat-model.md) · [SECURITY.md](SECURITY.md) · [CONTRIBUTING.md](CONTRIBUTING.md)

## Composants tiers

- [WebView2](https://learn.microsoft.com/microsoft-edge/webview2/) (Microsoft), en-tête
  `WebView2.h` du paquet NuGet `Microsoft.Web.WebView2` 1.0.4370.26, licence de type BSD : API
  du navigateur Edge des WebView (ADR-010). Sans modification dans
  [runtime/third_party/webview2](runtime/third_party/webview2/README.md)
  ([licence](runtime/third_party/webview2/LICENSE)) ; le chargeur `WebView2Loader.dll` reste hors
  du dépôt.
- [miniz](https://github.com/richgel999/miniz) 3.1.2 (+ 12 commits, `2948eeb`), licence MIT :
  deflate/inflate, CRC-32 et Adler-32 des natives de `java.util.zip`. Fichiers repris sans
  modification dans [runtime/third_party/miniz](runtime/third_party/miniz/README.md), avec leur
  [licence](runtime/third_party/miniz/LICENSE).
- [FreeType](https://freetype.org/) 2.13.2, tel qu'Android le livre (miroir AOSP
  `external/freetype`, `ba86f9b`), licence FTL : métriques, avances et contours des glyphes.
  Modules utiles seulement, sans modification, dans
  [runtime/third_party/freetype](runtime/third_party/freetype/README.md) ([licence](runtime/third_party/freetype/docs/FTL.TXT)).
- [HarfBuzz](https://harfbuzz.github.io/) 10.2.0 (version d'AOSP `external/harfbuzz_ng`), licence
  « Old MIT » : mise en forme du texte. Fichiers de la compilation unique `harfbuzz.cc`, sans
  modification, dans [runtime/third_party/harfbuzz](runtime/third_party/harfbuzz/README.md)
  ([licence](runtime/third_party/harfbuzz/COPYING)).
- [Skia](https://skia.org/), la copie d'Android 17 (AOSP `external/skia`, étiquette
  `android-17.0.0_r1`), licence BSD : moteur 2D du dessin des vues. Rendu CPU seulement, sans
  modification, dans [runtime/third_party/skia](runtime/third_party/skia/README.md)
  ([licence](runtime/third_party/skia/LICENSE)).
- [SQLite](https://www.sqlite.org/) 3.50.6, la copie d'Android 17 (AOSP `external/sqlite`,
  étiquette `android-17.0.0_r1`), domaine public : bases de données des applications
  (`android.database.sqlite`). `sqlite3.c` sans modification, sur le système de fichiers virtuel
  d'AnyAndroid, dans [runtime/third_party/sqlite](runtime/third_party/sqlite/README.md).
- [Expat](https://libexpat.github.io/) 2.7.1, la copie d'Android 17 (AOSP `external/expat`,
  étiquette `android-17.0.0_r1`), licence MIT : analyseur XML de SAX (`ExpatParser` de la libcore).
  Sources de `lib/` sans modification, dans [runtime/third_party/expat](runtime/third_party/expat/README.md)
  ([licence](runtime/third_party/expat/LICENSE)).
- [Tremolo](https://android.googlesource.com/platform/external/tremolo) 0.07, la copie d'Android 17
  (AOSP `external/tremolo`, étiquette `android-17.0.0_r1`), licence BSD : décodage Vorbis du
  `MediaPlayer` (`libvorbisidec`). Sources C sans modification, dans
  [runtime/third_party/tremolo](runtime/third_party/tremolo/README.md) ([licence](runtime/third_party/tremolo/NOTICE)).
- Le décodeur MP3 de PacketVideo, la copie d'Android 17 (AOSP `frameworks/av`,
  `media/module/codecs/mp3dec`, étiquette `android-17.0.0_r1`), licence Apache 2.0 : décodage MP3 du
  `MediaPlayer` et du `SoundPool` (`libstagefright_mp3dec`). Sources sans modification, dans
  [runtime/third_party/mp3dec](runtime/third_party/mp3dec/README.md) ([licence](runtime/third_party/mp3dec/NOTICE)).
- [BoringSSL](https://boringssl.googlesource.com/boringssl/), la copie d'Android 17 (AOSP
  `external/boringssl`, étiquette `android-17.0.0_r1`), licences Apache 2.0, OpenSSL et ISC :
  cryptographie et TLS sous conscrypt. Sources sans modification, dans
  [runtime/third_party/boringssl](runtime/third_party/boringssl/README.md) ([licence](runtime/third_party/boringssl/LICENSE)).
- La JNI de [conscrypt](https://github.com/google/conscrypt) (AOSP `external/conscrypt`, étiquette
  `android-17.0.0_r1`) et les en-têtes de libnativehelper, licence Apache 2.0 : `libjavacrypto`, les
  natives de `NativeCrypto`. Sources sans modification (trois remplacements faits à la compilation,
  décrits dans son README), dans
  [runtime/third_party/conscrypt](runtime/third_party/conscrypt/README.md) ([licence](runtime/third_party/conscrypt/LICENSE)).

## Licence et marques

Licence du projet **à décider** (ADR-002, décision D3 ; Apache-2.0 suggérée). Android est une
marque de Google LLC et Windows une marque de Microsoft. AnyAndroid n'est affilié à aucune de ces
sociétés ni certifié par elles. Le dépôt ne contient et ne distribue aucun binaire propriétaire.
