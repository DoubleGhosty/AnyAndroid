# Passation : prompt pour l'agent qui reprend AnyAndroid

Ce document est le prompt complet à donner à un agent IA qui poursuit le développement
**sans supervision**. Tout ce qui suit lui est adressé. Il est tenu à jour au fil des jalons
(dernière mise à jour : **25 décembre 2026** ; lis aussi [CLAUDE.md](../CLAUDE.md) et le §13).

**Pressé ? Lis le §8** (ce qui marche, ce qui n'est pas testé, le travail non fusionné, les défauts
connus) puis le §9 (quoi faire, dans l'ordre).

---

## 1. Ta mission

Tu reprends **AnyAndroid** (dépôt `DoubleGhosty/AnyAndroid`), un projet qui fait tourner des
applications Android **nativement sur Windows**, sans machine virtuelle ni émulateur : un
interpréteur Dalvik écrit en C++20, compilé pour Windows (MinGW-w64), qui exécute la vraie libcore
et le vrai `framework.jar` d'Android 17 (image GSI officielle `CP3A.260905.010`).

L'objectif final fixé par le propriétaire du projet : **Android en natif sur Windows, avec les
GApps qui fonctionnent** (étape G5 de l'[ADR-002](adr/ADR-002-objectif-gapps.md) : microG d'abord,
puis les services Google). Le chemin est découpé en étapes G0 à G5 et en jalons J0 à J10
(détails au §4 et dans [STATUS.md](STATUS.md)).

Tu travailles seul : personne ne répond à tes questions en direct. Le propriétaire a dit :
« tu continues, tu ne t'arrêtes pas sans me demander ; tu commit et push à chaque fois qu'il y a
une avancée intéressante ». Prends les décisions techniques toi-même, documente-les, et ne
t'arrête que pour ce qui relève vraiment de son choix (voir §2 et §3).

## 2. Règles non négociables

1. **Aucun contournement de sécurité de Google ni de tiers.** Ne cherche jamais à tromper Play
   Integrity, SafetyNet, la certification d'appareil (Play Protect), la vérification de licence,
   ni les règles d'un proxy ou d'un réseau. Le propriétaire l'a autorisé un jour (« si tu dois
   contourner quelque chose fais-le ») : cette autorisation **a été refusée et reste refusée**.
   Un appareil AnyAndroid se présente honnêtement comme non certifié. Les GApps qui l'exigent
   échoueront : c'est accepté, documenté, et ce n'est pas un bug à « corriger ».
2. **Rien d'extrait d'une image Android ni aucun binaire Google dans le dépôt.** Les entrées
   (system.img, libcore extraite, framework.jar, APK GMS, microG) vivent **hors du dépôt**
   (`tools/fetch-android-inputs.sh <dossier>`). Ni dans un commit, ni dans un test, ni dans une
   référence e2e.
3. **Honnêteté du runtime.** Une API absente échoue explicitement (`UnsatisfiedLinkError`
   « [AnyAndroid] méthode native de la plateforme non implémentée », ou statut `kUnsupported`).
   Une simulation sans effet est déclarée `S::kStub` ou `S::kPartial` avec une note en français.
   Une API de sécurité n'est jamais un stub permissif. `STATUS.md` dit la vérité, y compris sur
   ce qui échoue.
4. **Données non fiables.** Tout ce qui vient d'une image Android ou d'Internet est non fiable :
   télécharge dans un dossier vide qui lui est propre, lance Python avec `-I`, ne l'exécute pas.
   Le Drive du propriétaire, s'il est connecté, se lit en lecture seule.
5. **Licences.** Pas de dépendance tierce sans revue (licence, maintenance, sécurité). Le code
   d'AOSP dont tu t'inspires (HWUI, Skia, minikin) est sous Apache 2.0 / BSD : reproduire un
   algorithme et ses constantes est permis ; cite la source dans le commentaire d'en-tête.

## 3. Méthode de travail

- **Langue** : tu réponds au propriétaire dans la langue qu'il emploie (anglais en décembre) ; messages de commit, documentation et
  messages destinés à l'utilisateur en français ; commentaires du code en anglais.
- **Branches** : seule `main` existe sur GitHub. Un robot (`progress.yml`) y commite après chaque push
  (« chore(progress)… [skip ci] ») : **toujours** `git fetch origin && git rebase origin/main` avant de
  pousser, jamais de `--force`. N'ouvre pas de pull request sans demande explicite.
- **Un `git worktree` par agent**, avec son propre dossier de construction (`C:/aa-<sujet>`). Ne copie
  jamais `AA_HOST_DEX` ni `AA_SAMPLES_DIR` d'un autre `CMakeCache.txt` : ils désignent les fichiers de
  l'autre construction, qui seraient écrasés. Deux agents au plus. Depuis le 25 décembre, l'un d'eux travaille
  dans `C:\aa-cli` (branche `dev-cli`) : il commite sans pousser et ne touche ni à STATUS, ni à HANDOFF, ni à
  RESTE-A-FAIRE ; son travail est relu, ses tests relancés, puis ses commits repris dans `main`.
- **Commits** : un commit par avancée cohérente, message en français avec un titre
  `type(étape/jalon): résumé` (ex. `feat(G3/J4): …`, `fix(vfs): …`) et un corps qui explique le
  pourquoi et la preuve, avec les nombres exacts. **Aucune ligne `Co-Authored-By` ni mention d'une
  IA** : le propriétaire est le seul auteur (CLAUDE.md §6). Relis `git diff --cached` en entier avant
  chaque commit : un fichier partagé peut porter les lignes d'un autre agent.
- **Fins de ligne** : certains fichiers sont en **CRLF** (`git ls-files --eol <fichier>` :
  `i/crlf`). Ne les réécris jamais en mode texte Python : édite-les en binaire
  (`open(p,'rb')`, remplacements de `bytes` avec `\r\n`). Au 23 décembre il en reste quatre :
  `runtime/image/source.cpp`, `runtime/resources/res_config.cpp`, `res_table.cpp` et `res_table.h`.
- **CI Windows réelle** : chaque push lance `.github/workflows/windows.yml` (Windows Server,
  MSYS2 UCRT64, GCC récent, `-DAA_WARNINGS_AS_ERRORS=ON`, sans les entrées Android : 29 suites).
  Vérifie-la après chaque push (`gh run list --workflow windows.yml`, puis
  `gh run view <id> --log-failed`). Elle attrape ce que wine ne voit pas : includes transitifs
  différents (ajoute toujours l'en-tête standard que tu utilises), résolution des minuteurs,
  sémantique de fichiers NTFS. Une CI rouge sur ton commit se corrige immédiatement.
- **Orchestration** : pour une tâche lourde (revue, recherche large), tu peux lancer des
  sous-agents en parallèle, avec une vérification contradictoire de leurs conclusions.
- **Rapport** : quand tu t'arrêtes, résume ce qui est fait (avec les commits), ce
  qui est vérifié et comment, ce qui échoue encore.

## 4. Le projet en bref

Lis d'abord, dans cet ordre : [README.md](../README.md), [STATUS.md](STATUS.md),
[CONTRIBUTING.md](../CONTRIBUTING.md), les ADR (`docs/adr/`), puis
[l'évaluation d'ANDROWIN](evaluations/ANDROWIN.md).

Architecture (ADR-001, ADR-003) :
- `runtime/dex-engine/` : chargeur DEX, interpréteur Dalvik (tous les opcodes), classes de base
  (`core_classes.cpp`), threads Java sur threads Windows avec **verrou global** (GIL),
  ramasse-miettes conservateur, JNI. Poignées d'objets 32 bits (`rt::Handle`).
- `runtime/framework-bridge/` : les **méthodes natives** de la libcore (`libcore_*.cpp`, ADR-004)
  et du framework (`framework_*.cpp`), enregistrées par `NativeRegistry::bind(classe, nom,
  signature, fn, statut, note)`. Plus un ancien « mode pont » (classes Android réécrites en C++,
  `android_*.cpp`) utilisé par `anyandroid run`.
- `runtime/vfs/` : système de fichiers virtuel (ADR-005) : image système en lecture seule, APEX,
  APK, bac à sable hôte par application pour `/data` et `/sdcard` (noms encodés, points
  d'analyse refusés, sémantique POSIX de `unlink`/`rename`).
- `runtime/image/` : lecteur d'images Android (sparse, ext4, erofs) sans montage.
- `runtime/resources/` : `resources.arsc` et XML binaire.
- `runtime/common/` : utilitaires, dont **`clock.h`** (horloge monotone unique, attentes précises).
- `runtime/android-host/` : le **code d'hôte Java** (ADR-006), compilé par javac + D8 en
  `anyandroid-host.dex` : `SystemServer` (services système locaux, sans `system_server` ni
  `Parcel`), `Launcher` (démarrage J4), sondes de test. `stubs/` contient des **déclarations**
  écrites à la main du framework, seulement pour compiler : à l'exécution ce sont les vraies
  classes de `framework.jar`.
- `apps/cli/` : la commande `anyandroid` (`inspect`, `run`, `exec`, `image`, `libcore`, `gaps`,
  `compat`…). `tools/apkgen/` reconstruit les APK d'exemple depuis smali (aucun SDK requis).
- `tests/unit/` (harnais maison, `TEST(nom)`), `tests/e2e/` (sorties de référence),
  `tests/check_handle_kinds.cmake`, fuzzing.

Étapes (ADR-002) : G0 socle, G1 runtime Dalvik, G2 libcore AOSP et G3 vrai framework sont
**terminées** ; G4 code natif et G5 services Google sont en cours. Hors des étapes : OpenGL ES
(ADR-014), média, vitesse, intégration à Windows. État exact au §8.

## 5. Mettre en place l'environnement

**Sous Windows** (l'environnement actuel, machine du propriétaire) : MSYS2 UCRT64 dans
`C:/msys64/ucrt64` (GCC 16, clang, lld, CMake, Ninja), JDK 17, Git Bash. Toutes les entrées sont
dans `C:/aosp`, hors du dépôt : `aosp17/system.img`, `libcore17/`, `gms17/system.img`, `gapps17/`
(GmsCore, Phonesky), `microg/`, `apps/` (cinq applications F-Droid), `tools/` (R8, WebView2). Avant
toute commande : `export PATH="/c/msys64/ucrt64/bin:$PATH"`. `C:/AnyAndroid` est une **jonction** vers
le dossier de Téléchargements : un chemin relatif `../x` part du vrai dossier, pas de `C:/`.
`image cat` et `image ls` demandent `MSYS_NO_PATHCONV=1` sous Git Bash.

Le projet se construit aussi sous Linux en compilation croisée, avec les tests exécutés par **wine**
(sessions d'octobre ; non revérifié depuis, et sans GPU, WIC ni Media Foundation garantis).

Sous Linux (Ubuntu) :
```bash
sudo apt-get install -y mingw-w64 g++-mingw-w64-x86-64-posix cmake ninja-build wine64 openjdk-21-jdk-headless python3 curl unzip
```
Fichier de chaîne d'outils (hors dépôt, par exemple `~/mingw.cmake`) :
```cmake
set(CMAKE_SYSTEM_NAME Windows)
set(CMAKE_SYSTEM_PROCESSOR x86_64)
set(CMAKE_C_COMPILER x86_64-w64-mingw32-gcc-posix)
set(CMAKE_CXX_COMPILER x86_64-w64-mingw32-g++-posix)
set(CMAKE_RC_COMPILER x86_64-w64-mingw32-windres)
set(CMAKE_FIND_ROOT_PATH /usr/x86_64-w64-mingw32)
set(CMAKE_FIND_ROOT_PATH_MODE_PROGRAM NEVER)
set(CMAKE_FIND_ROOT_PATH_MODE_LIBRARY ONLY)
set(CMAKE_FIND_ROOT_PATH_MODE_INCLUDE ONLY)
set(CMAKE_CROSSCOMPILING_EMULATOR wine)
```
Entrées Android (hors dépôt ; accepter la licence GSI de developer.android.com) :
```bash
# construire d'abord la CLI (§6), puis :
AA_CLI="wine $PWD/build/apps/cli/anyandroid.exe" tools/fetch-android-inputs.sh ~/aosp --r8 --gms --microg
```
Résultat attendu : `~/aosp/aosp17/system.img`, `~/aosp/libcore17/` (chemin de classes
d'amorçage), `~/aosp/tools/r8-9.5.23.jar`, et avec les options `gms17/`, `gapps17/`, `microg/`.
Dans les sessions passées, ces fichiers étaient sous `/root/aosp`.

Pour les outils de `tools/dev/`, extrais une fois `framework.jar` :
```bash
wine build/apps/cli/anyandroid.exe image cat Z:$HOME/aosp/aosp17/system.img \
    /system/framework/framework.jar --output Z:$HOME/aosp/dex/framework.jar
```

## 6. Construire et tester

Sous Windows, dans l'arbre principal (`build-aa` est déjà configuré avec toutes les entrées) :
```bash
cd /c/AnyAndroid/build-aa && export PATH="/c/msys64/ucrt64/bin:$PATH"
cmake . && cmake --build . -j4
ctest -j6                               # 359 suites, environ 25 min ; rien d'autre sur la machine
ctest -R "process-gl-" --repeat until-fail:3 --output-on-failure
./tests/aa_unit_tests gl_               # tests unitaires filtrés par nom
```
Pour un nouvel arbre : reprendre les variables `AA_*` de `build-aa/CMakeCache.txt`, **sauf**
`AA_HOST_DEX` et `AA_SAMPLES_DIR`. Applications F-Droid : `tools/fetch-android-inputs.sh <dossier>
--arm64-apps`. Pour simuler une machine sans GPU : `AA_NO_GPU=1` ; sans Media Foundation :
`AA_NO_MEDIA_FOUNDATION=1` (les tests concernés sont alors « sautés », comme sur la CI).

Une référence se régénère par `tr -d '\r' < build-aa/tests/e2e-X.txt > tests/e2e/expected/X.txt`, après
avoir lu et compris la différence.

Le reste de cette section décrit la construction sous Linux et l'état d'octobre.

```bash
cmake -S . -B build -G Ninja -DCMAKE_TOOLCHAIN_FILE=$HOME/mingw.cmake \
  -DAA_LIBCORE_DIR=$HOME/aosp/libcore17 -DAA_SYSTEM_IMAGE=$HOME/aosp/aosp17/system.img \
  -DAA_R8_JAR=$HOME/aosp/tools/r8-9.5.23.jar
ninja -C build
WINEDEBUG=-all ctest --test-dir build -j8 --output-on-failure
WINEDEBUG=-all wine build/tests/aa_unit_tests.exe [filtre]   # tests unitaires seuls, filtre par nom
```
État au 2026-10-24 (campagne complète, [rapport](reports/tests-2026-10-24.md)) : **50 suites,
toutes vertes sous wine** (49 suites et la fixture `wineserver` ; dont `e2e-host-libcore`,
`e2e-host-net`, `e2e-host-nio`, `e2e-launch`, `e2e-process-launch`, `e2e-process-input`,
`e2e-process-back`, `e2e-process-toast(-end)`, `e2e-process-nav(-back)`,
`e2e-process-dialog(-answer, -back)`), **199 tests unitaires**, build depuis zéro sans
avertissement. Sous wine, la fixture `wineserver` lance le serveur **et les processus d'appui de wine**
(`services.exe`, `winedevice.exe`… démarrés par un `cmd /c exit`) avant les tests, détachés
de leurs tubes : sinon le premier test lancé reste bloqué jusqu'à la fin du serveur ou jusqu'à
son délai, car ces processus héritent de sa sortie (corrigé le 24 octobre : seul le serveur
était démarré, d'où un `e2e-hello-exec` en échec par délai sur une première passe ; reproduit
par 10 essais à froid à 33 s, 1,9 s après correction). Un serveur persistant (`-p30`) d'une
passe précédente est repris ; un autre est attendu jusqu'à 30 s. La CI
Windows (27 suites) ne démarrait plus le 23 octobre : toutes les exécutions échouaient en quelques
secondes sans journal, un problème du compte GitHub Actions et non du code.
Avec `-DAA_ARM64=ON` (activé par la CI Windows), dynarmic et le module `runtime/arm64` sont
construits et le chargeur ELF exécute les `.so` AArch64 par traduction
([ADR-013](adr/ADR-013-bibliotheques-arm64.md) ; tests unitaires `arm64_runs_aarch64_library` et
`arm64_calls_the_host`, `arm64_is_called_back_by_the_host`,
`arm64_atomics_and_host_pointers`, `arm64_sees_arm64_structures` ; e2e `process-native-lib-arm64`, une
APK dont le code natif n'existe qu'en `lib/arm64-v8a` ; e2e `process-mupdf-arm64` avec
`-DAA_MUPDF_APK`, la vraie lecture de PDF MuPDF d'F-Droid, `tools/fetch-android-inputs.sh --mupdf`).
Avec `-DAA_R8_JAR` le code d'hôte Java est construit et les suites `host-probe`,
`host-services` et `launch` s'ajoutent (elles exigent aussi `AA_SYSTEM_IMAGE`).

Pièges connus :
- `e2e-hello-exec` a échoué une fois sous forte charge parallèle puis passé seul : relance avant
  de conclure, mais ne déclare jamais « instable » sans avoir cherché la cause.
- Une référence e2e (`tests/e2e/expected/*.txt`) se **régénère en exécutant la commande exacte**
  de `tests/CMakeLists.txt` (même répertoire de travail `build/tests`, chemins `Z:`), jamais à la
  main : une attente écrite sans exécution (« BasicApp ») a déjà été fausse.
- Une sortie e2e ne doit pas dépendre de la date : `DateFormatSymbols.getZoneStrings` d'Android 17
  remplit les noms courts absents d'ICU avec le décalage **du moment** (`GMT+02:00` l'été,
  `GMT+01:00` l'hiver, sur un téléphone aussi). La référence de `host-libcore`, générée le
  24 octobre, a échoué le 7 décembre pour cette raison ; la sonde compare désormais ces noms au
  décalage courant.
- Après ajout d'API au mode pont : `wine build/apps/cli/anyandroid.exe compat --markdown >
  docs/compatibility/api-matrix.md`. Couverture des natives de la libcore :
  `anyandroid libcore natives --bootclasspath <libcore17>`.
- **Aucun test n'ouvre le vrai micro.** `AA_HOST_MICROPHONE` vaut `none` pour `unit` et par défaut dans les e2e, ou
  `tone [hertz [fréquence [voies [ms]]]]` : une sinusoïde ; après `ms`, le micro est débranché. Sondes : `RecordProbe`,
  `NativeRecordProbe` et l'exemple `samples/native-record`. `ProcessLauncher.permissionFromProbe(paquet, permission,
  accordée)` accorde ou retire une permission en cours de route ; `InputPolicy` (`opensles_record.h`) est le point par où
  les tests unitaires remplacent la politique du son.
- **Aucun test n'ouvre ni n'énumère la vraie webcam.** Absente, `AA_HOST_CAMERA` laisse prendre la webcam : la mettre à `none`
  (ou `pattern`, `host_camera.h`) pour tout lancement à la main d'`anyandroid.exe` ou d'`aa_unit_tests.exe` sans CTest ;
  `run_check.cmake` et `unit` le font. Seul `tools/dev/try-camera.sh`, pour le propriétaire, l'ouvre.
- **Aucun test ne lit la vraie position.** `AA_HOST_LOCATION` vaut `none` pour `unit` et par défaut dans les e2e,
  `denied` (refus de Windows), ou des lieux `[secondes:]latitude,longitude[,précision[,altitude]]` séparés par des
  espaces, avec `fail=n`, `unplug=ms`, `deny=ms`. **Absent, c'est Windows** : le mettre dans tout lancement à la main.
  Une position ne va ni dans un journal, ni dans une trace, ni dans un message d'exception.
  `ProcessLauncher.locationFromProbe()` dit qui écoute, sans position. Ne jamais laisser WebView2 accorder
  `COREWEBVIEW2_PERMISSION_KIND_GEOLOCATION`.
- **Aucun test ne lit les vrais capteurs.** `AA_HOST_SENSORS` vaut `none` pour `unit` et par défaut dans les e2e, ou des capteurs
  `type=valeurs[@ms:valeurs…]` séparés par des espaces (`host_sensors.h`). **Absent, c'est Windows** : le mettre dans tout
  lancement à la main. Seul `tools/dev/try-sensors.sh`, pour le propriétaire, les lit.
- **Aucun test ne prend les vraies voix.** `AA_HOST_VOICES` vaut `none` pour `unit` et par défaut dans les e2e, ou des voix
  `LANGUE:NOM[@MS]` séparées par des espaces (`host_voices.h`). **Absent, c'est Windows** : le mettre dans tout lancement à la main.
  Un e2e qui fait parler prend `--audio-summary`, que les processus enfants reçoivent aussi. Seul `tools/dev/try-voices.sh` les prend.
- **Aucun test n'imprime sur une vraie imprimante.** `AA_HOST_PRINTERS` vaut `none` pour `unit` et par défaut dans les e2e, ou des
  imprimantes simulées `NOM[:gray]` séparées par des espaces, qui disent sur la sortie ce qu'elles reçoivent (`host_printers.h`).
  **Absent, c'est Windows** : le mettre dans tout lancement à la main. `windows:NOM|FICHIER` n'en laisse voir qu'une, et donne un
  fichier de sortie à un pilote qui en écrit un (`windows:Microsoft Print to PDF|C:/…/essai.pdf`, la voie d'essai du vrai pilote).
  Choisie sans ce fichier, « Microsoft Print to PDF » ouvre le dialogue « Enregistrer » de Windows. `tools/dev/try-printers.sh` lit
  les noms et n'imprime que sur elle.
- **Applications système de l'hôte** (`apps/host_app.cmake`, `kHostApps`, `HostApps.java`), montées en `/vendor/app`, uid réservés :
  `com.anyandroid.tts` (`apps/speech`) 19990, `com.anyandroid.print` (`apps/print`) 19991, `com.anyandroid.stt` (`apps/recognition`)
  19992, `com.anyandroid.credential` (`apps/credential`) 19993, que toutes les applications voient. Le prochain est 19994.
- **Aucun test n'ouvre Windows Hello.** `AA_HOST_HELLO` vaut `none` pour `unit` et par défaut dans les e2e, ou une suite de réponses (`ok`,
  `refus`, `annule`, `epuise`, `occupe`, chacune avec `@ms`), une par demande. **Absent, c'est Windows** : le mettre dans tout lancement à
  la main avec `--window`. Seul `tools/dev/try-hello.sh`, pour le propriétaire, l'ouvre.
- **Une seule réussite possible** pour « est-ce bien vous ? » : `hello::Result::kVerified`, lu dans `AuthService.answered`, seul endroit qui
  appelle `DeviceCredential.verified`. Ne jamais l'appeler ailleurs. `DeviceCredential` est la seule source de « l'appareil a un code ». Une
  méthode de service absente de l'hôte répond une valeur neutre (`null`, 0) : pour tout ce qui vérifie quelqu'un, l'écrire et la faire
  échouer.
- **Un service qui garde quelque chose d'une application** s'inscrit à `packages.changes.onRemoval` dans son constructeur, et l'ôte. Son état
  (`/data/system`) est propre à chaque application lancée par AnyAndroid, les applications installées sont communes : une désinstallation
  faite par un autre lancement est rattrapée au démarrage (`PackageChanges.catchUp`). Un uid n'est jamais rendu : `/data/app/packages.list`
  garde la ligne du paquet parti (« - »).
- **Aucun test ne se sert des vrais reconnaisseurs.** `AA_HOST_RECOGNIZERS` vaut `none` pour `unit` et par défaut dans les e2e, ou des
  reconnaisseurs `LANGUE:PHRASE[|AUTRE...]` séparés par des virgules (`host_recognizers.h`) ; phrase vide : rien de compris ; `!` : en
  panne. **Absent, c'est Windows** : le mettre dans tout lancement à la main. Seul `tools/dev/try-recognition.sh` s'en sert, sans micro
  ni haut-parleur.
- **`getCallingPid()` vaut 0 dans un appel `oneway` reçu par une application**, comme sur Android. Les services de l'hôte voient encore
  l'émetteur : un nouveau service ne doit pas compter dessus. `RecognitionService` appelle `onStartListening` avant de vérifier la
  permission de l'appelant : n'y rien ouvrir.
- **Une application d'essai ne dit que ce qu'`apkgen` sait écrire.** Le framework lit les attributs du manifeste par leur numéro
  (`kAndroidAttrs`, `axml.cpp`) ; depuis le 2 janvier un attribut `android:` inconnu arrête la construction au lieu d'être perdu.
  Le numéro se lit dans le jar : `jarapi.py … fields 'android.R$attr'`.
- **Qui voit qui** : `PackageService.uidSees`, qui compte aussi ce qu'une activité lancée pour un résultat ou un droit sur un Uri rend
  visible (`grantImplicitAccess`, perdu au redémarrage). Un service qui nomme un paquet à une application doit le demander.
- **Une socket de Java ne bloque jamais côté Windows** ; c'est le descripteur qui attend (`OpenFile::host_socket_wait`). Une
  bibliothèque native qui pose `O_NONBLOCK` doit le dire au descripteur (`host_socket_nonblocking`) : oublié, la bibliothèque TLS de
  GmsCore attendait en tenant son verrou et la connexion des messages poussés n'aboutissait plus (e2e `net-gmscore-fcm`).
- **Où toucher dans une application de l'image** : `--probe aa.host.ViewsProbe` écrit ses vues, leur place et leur texte, huit
  secondes après son passage au premier plan.
- **Interfaces COM absentes de l'en-tête de MinGW** : ne jamais les déclarer dans un espace de noms anonyme. GCC n'y voit aucune
  classe qui les implémente et supprime leurs appels, souvent sans avertissement.
- **Aucun test ne touche au presse-papiers de l'utilisateur** : station de fenêtres Windows à part (`test_clipboard.cpp`) ou étape
  `copy`, `copy-file`, `copy-image` d'un script. Un essai de la vraie fenêtre se fait de la même façon, sans gêner l'utilisateur.
- **Glisser-déposer** : `drag X1 Y1 X2 Y2 [MS]` et `drop-file X Y FICHIER` dans un script. `DoDragDrop` de Windows ne rend jamais la
  main sur une station de fenêtres à part (`GetCursorPos` y échoue) : un test appelle l'`IDropTarget` lui-même.
- **Méthode de saisie** : `commit TEXTE` et `compose TEXTE` dans un script (« ^ » : le curseur, « [ ] » : la clause convertie, rien :
  abandon) ; `text` frappe des touches. Le curseur d'un champ clignote : `settle` de 500 ms ou plus n'aboutit pas, mettre `sleep`.
  Windows ne donne un contexte de saisie qu'à un fil qui a une fenêtre, sur un bureau de la station interactive : le test
  (`test_input_method.cpp`) a son bureau à lui, et écrit la composition à la place d'une méthode de saisie.
- **`/proc`** : ajouter un fichier dans `ProcMount::node` ; ce que les couches hautes savent passe par `vfs::ProcessView`, posé par
  `bionic::publish_process_view`. `mappings()` est appelé sous le GIL : ne jamais y prendre le verrou de `mman.cpp`, tenu pendant
  que `mmap` attend le VFS (interblocage) ; le registre de `process_view.cpp` a son propre verrou.
- **Exécuter une bibliothèque de l'image** : `image_symbol(rt, "libX.so", "fonction")` la charge de `/system/lib64` dans son espace de
  noms (`framework_pdf.cpp` sert de modèle : appels sous `run_blocking` après `elf::attach_thread`, descripteurs lus par les shims). Une
  bibliothèque JNI d'un module s'ajoute à la table de `load_platform_library`. `anyandroid native load <a.so> <b.so>…` dit d'abord si
  tout se charge.
- **Clavier du PC** : avec `--window`, la disposition de Windows ; sans fenêtre, aucun, ou celui de `AA_HOST_KEYBOARD=<fichier.kcm>`
  (exemples dans `tests/e2e/data/keyboards`). Dans un script, `keys KEYCODE_2` est la touche 2 ; `keys 2` est le code 2.
- **`aa.launcher`** (les `…FromProbe` de `ProcessLauncher`) ne répond qu'à un lancement avec `--probe` : toute
  application peut l'atteindre.
- Le motif d'`UNORDERED` (`aa_e2e`, `run_check.cmake`) ne commence pas par « ^ ». `IGNORE <motif>` retire des lignes de
  la sortie et de la référence, mais après qu'`UNORDERED` les a comparées. `settle` n'aboutit pas sur un écran qui change chaque seconde : `wait-pixel`.
- **AVX2 sous Windows** : GCC n'aligne pas la pile à 32 octets (bogue 54412). Les fichiers AVX2 de libvpx sont assemblés
  avec `-Wa,-muse-unaligned-vector-move` ; sans cela, plantage au hasard. `VPX_SIMD_CAPS=0` force le C, `0x3f` coupe AVX2.
  Sa configuration se régénère par `runtime/third_party/libvpx/config/x86_64/generate.py`.
- **Accès alignés** : le GCC de MSYS2 16.2.0-6 (ce poste) remplace tout accès SSE aligné par un accès non aligné ; le
  16.2.0-9 (la CI) ne le fait plus. Une adresse mal alignée passe donc ici et plante là-bas (28 décembre, un test des
  filtres de libvpx). Pour voir la même chose : `cmake -DCMAKE_C_FLAGS=-malign-vector-insn` dans un dossier à part.
- **`flush` d'un décodeur** : `media::drop_decoded`, jamais `pending.clear()` : un changement de format n'est annoncé
  qu'une fois.
- **D8 et `--classpath`** : lui donner une archive, pas un dossier (10 s au lieu de 6 min).

## 7. Outils de développement (`tools/dev/`)

- `gen_gles.py` : génère les liaisons d'`android.opengl.GLES*` depuis le vrai `framework.jar`
  (`gles*_generated.inc`, à ne pas éditer à la main).
- `jarapi.py` : l'API **réelle** d'un jar/DEX. Avant d'écrire une native ou une déclaration de
  `stubs/`, vérifie la signature :
  `python3 -I tools/dev/jarapi.py ~/aosp/dex/framework.jar natives 'android.graphics.Canvas'`,
  `… methods <classe>`, `… fields <classe>` (avec les constantes statiques), `… classes <motif>`.
- `anyandroid libcore natives --bootclasspath <libcore> --orphans` : les liaisons natives qui ne
  correspondent à aucune méthode native réelle (signature inventée, ou méthode non native) ; le
  runtime ne les appelle jamais. À lancer après avoir ajouté une liaison.
- `dis.sh` : désassemble une classe avec notre désassembleur
  (`AA_CLI="wine build/apps/cli/anyandroid.exe" tools/dev/dis.sh <jar> <classe> [méthode]`).
- `launch.sh` : recompile et lance le lanceur J4 avec la trace des services
  (`AA_BUILD=build AA_INPUTS=~/aosp tools/dev/launch.sh`) ; affiche la fin de la sortie et la
  chaîne d'exceptions. C'est la boucle de travail de G3 : lancer, lire le premier
  `UnsatisfiedLinkError` ou la première exception, l'implémenter fidèlement, relancer.
- Processus figé : `AA_STACKS_AFTER_MS=45000` écrit au bout de ce délai la pile Java de chaque fil
  sur la sortie d'erreur (`ProcessLauncher.dumpStacksLater`), puis toutes les `AA_STACKS_EVERY_MS` ; un
  relevé entier par processus, à son nom, clos par « fin des piles ».
- Sources d'AOSP : `curl -sS "https://android.googlesource.com/platform/frameworks/base/+/refs/heads/main/<chemin>?format=TEXT" | base64 -d`
  (HWUI : `libs/hwui/...`, JNI graphique : `libs/hwui/jni/...`) ; Skia :
  `platform/external/skia/+/refs/heads/main/src/core/...`. Range-les dans un dossier de travail
  hors du dépôt.

## 8. Où en est le projet (28 décembre 2026)

Cette section dit l'état **vérifié** au 28 décembre. Le détail
des preuves est dans [STATUS.md](STATUS.md), la liste longue de ce qui manque dans
[RESTE-A-FAIRE.md](RESTE-A-FAIRE.md). L'ancien relevé d'octobre suit au §8.6.

**Pour reprendre**, dans cet ordre :
1. **Finir les bibliothèques NDK** : `libc`, `libm`, `libdl`, `liblog`, `libz` et `libjnigraphics` ont tout ce que le NDK
   offre ; restent `libandroid` (16 symboles : `AInputReceiver`, `AInputTransferToken`, `AMemoryBudgetManager`), `libmediandk` (105), et un vrai `dlclose`. Modèles : `runtime/bionic/calendar.cpp` (code d'après la source de bionic) et
   `tests/native/elf/ndk_time.c` (test compilé pour les deux architectures). Mesure : `tools/dev/ndk_coverage.py`.
2. **Fin des plantages** : dialogue d'une application qui plante sans cesse, processus « mauvais » (`AppErrors`).
3. Les points 6, 8, 9 et 10 du §9.

Pour un deuxième agent, des sujets indépendants : décodage au fil de l'eau et vitesse de lecture dans `MediaPlayer`,
extracteur MPEG-2 TS, FLAC dans Ogg et MP4.

### 8.1 Ce qui marche

« e2e » = test automatique sur le vrai framework d'Android 17. « À la main » = essayé et vu, sans
test automatique.

| Domaine | Ce qui marche | Preuve |
|---|---|---|
| Applications AOSP | DeskClock, Calendar, Settings, Contacts, Dialer, Messaging, DocumentsUI, Browser2 | e2e `process-deskclock*`, `process-calendar*`, `process-settings*`, etc. |
| Processus (ADR-011, 012) | un processus Windows par `android:process`, `system_server` à part, Binder, fenêtres et entrées des enfants | e2e `host-processes`, `process-bind*` |
| Comptes Google | connexion d'un vrai compte dans GmsCore, Play Store connecté, arrivé sur `AssetBrowserActivity` | **à la main** le 22 décembre ; e2e jusqu'à l'écran de connexion |
| Cloud Messaging | checkin, connexion à `mtalk.google.com` ; une application obtient un jeton et **reçoit un message** | **à la main** le 28 décembre (projet du propriétaire) ; e2e `net-gmscore-fcm`, `net-fcm-refused` (réseau) |
| Maps, YouTube | sans compte : carte, recherche, fiche d'un lieu ; accueil, recherche, vidéo lue sur sa page | **à la main** le 28 décembre |
| Sessions multimédias, routes audio | `MediaSession`, contrôleurs, touches ; `MediaRouter`, lecteurs actifs | e2e `process-media-session`, `process-media-router` |
| Octrois d'URI | fichier d'un fournisseur non exporté donné à une autre application, puis repris | e2e `process-providers`, `-refused` |
| Installation | sessions de `PackageInstaller`, APK **local** installé puis lancé ; mis à jour ; désinstallé, avec ou sans ses données | e2e `process-install*`, `process-update*`, `process-uninstall*` |
| Choix d'une application | feuille de partage et « Ouvrir avec » de l'image et du framework | e2e `process-share*`, `process-open-with*` |
| « Est-ce bien vous ? » | `BiometricPrompt`, code de l'appareil, clés qui l'exigent, par Windows Hello | e2e `process-hello*` ; vraie invite jamais ouverte |
| Permissions | vrai dialogue du `PermissionController`, accord gardé au redémarrage, refus | e2e `process-permission-*` |
| Code natif x86_64 | ELF, bionic, JNI, TLS, fils, sockets, signaux nés des fautes, `setjmp` | tests `elf_*`, `bionic_*`, e2e `process-native-lib` |
| Code natif ARM64 (ADR-013) | traduction par dynarmic ; MuPDF, Vanilla, Square Chess, CrossWords, GoDroid jouables | e2e `process-*-arm64` |
| Exécutables natifs | `ProcessBuilder` lance un ELF de l'application (GnuGo dans GoDroid) | e2e `host-exec`, `host-exec-arm64` |
| Mémoire partagée | `SharedMemory`, `memfd`, `ASharedMemory`, grands blobs de `Parcel` | e2e `host-processes`, test `bionic_shared_memory` |
| PDF | `PdfRenderer` et `PdfEditor` sur les bibliothèques de l'image, exécutées telles quelles (`native_libraries.cpp` : `load_platform_library`, `image_symbol` ; `framework_pdf.cpp`) | e2e `host-pdf` |
| Espaces de noms, ICU | `elf::Namespace` : application, module de l'image, `/system/lib64` ; `libicu.so` pour le code natif | tests `elf_*`, `arm64_lib*`, e2e `process-native-system*` |
| Couches d'une application | `ASurfaceControl`, `ASurfaceTransaction`, `SurfaceControl.Transaction` (`framework_surface.cpp`, `native_surface_control.cpp`, `surface_layers.h`) | test `surface_compositor_walks_the_layer_tree`, e2e `process-native-surface*` |
| Images partagées | `AHardwareBuffer`, `HardwareBuffer`, `EGLImage`, `AImageReader`, `ASurfaceTexture` | tests `native_buffers_*`, e2e `process-gl-native`, `-arm64` |
| `libjnigraphics`, polices | `AImageDecoder`, tous les formats de `Bitmap` ; `AFont`, `ASystemFontIterator` | e2e `process-native-images`, `process-native-system`, `-arm64` |
| Descripteurs surveillés | `MessageQueue.addOnFileDescriptorEventListener` (sockets, tubes) | e2e `host-fd-events` |
| Images | GIF et WebP par Skia, animés compris (`image_animation.h`, `AnimatedImageDrawable`, `Movie`) ; PNG par notre décodeur ; JPEG, BMP, ICO et HEIF par WIC ; `compress` en JPEG, PNG et WebP ; `BitmapFactory`, `BitmapRegionDecoder` et `ImageDecoder` avec leurs options | tests `graphics_platform_codecs_*`, `image_animation_*`, `animated_image_*`, e2e `host-images`, `process-animated-image` |
| Photos | `/sdcard` commun à l'appareil, analysé par MediaProvider dans MediaStore ; Gallery2 : album, grille, photo en plein écran, glissement, zoom | e2e `process-gallery-album`, `-photo` |
| Média | `MediaCodec` AAC et H.264 (Media Foundation), MP3, Vorbis, Opus, FLAC, PCM, VP8, VP9, AV1, HEVC, MPEG-4 et H.263 (sans elle), `MediaExtractor` MP4/M4A/ADTS/MP3/Ogg/WAV/FLAC/Matroska/WebM, `MediaPlayer` et `MediaMetadataRetriever` : les mêmes | e2e `host-media-*`, `process-media-player-*`, `process-video-codecs` |
| Vidéo sur une `Surface` | `MediaCodec` et `AMediaCodec` vers une fenêtre ou une `SurfaceTexture` : heure, rotation, couleurs, `onFrameRendered` | e2e `process-video`, `process-video-texture`, `process-native-video`, `-arm64` ; tests `video_output_*` |
| Vidéo dans `MediaPlayer` | les sept formats vidéo, `VideoView`, `seekTo`, boucle, rotation, pistes | e2e `process-video-view`, `-vp8`, `-vp9`, `-av1`, `-hevc`, `-mpeg4`, `-h263`, `process-media-player-video` |
| Microphone | `AudioRecord`, AAudio et OpenSL ES ; permission, silence en arrière-plan | e2e `process-record`, `process-native-record`, `-arm64` ; vrai micro non essayé |
| Position | `LocationManager`, page web, GmsCore ; précise, approchée, arrière-plan | e2e `process-location*`, `process-webview-location`, `process-gms-location` ; vraie position non essayée |
| Opérations des permissions | mode d'après la permission et le premier plan | e2e `process-app-ops` |
| `SurfaceTexture` | images d'un `Canvas`, d'EGL ou d'un codec en texture externe | e2e `process-surface-texture` |
| Son natif | `libOpenSLES` (lecteur sur file de tampons) et `libaaudio` (écriture et rappels), x86_64 et arm64 | e2e `process-native-sound`, `-arm64` ; tests `opensles_*`, `aaudio_*` |
| Plantage | « FATAL EXCEPTION », processus tué, écran d'en dessous relancé avec son état | e2e `process-crash*` |
| Langue et fuseau | ceux de Windows avec `--window`, ou `--locale` et `--timezone` | e2e `process-region*` ; à la main sur un Windows français |
| Identité partagée | `android:sharedUserId` : uid, permissions, données et processus communs, signatures vérifiées | e2e `process-shared-user` |
| Volumes | flux, muet, touches, sonnerie, mode d'appel, appliqués au son de tous les processus et gardés | e2e `process-volume`, `-restart`, `process-loudness` |
| Barres du système | masquées et remontrées par l'application ; absentes par défaut (`/data/system/system_bars`) | e2e `process-system-bars*` |
| Réseau du PC | adresses, routes, DNS, perte et retour, page de connexion, tâches qui exigent un réseau | e2e `process-connectivity`, `process-job-network` |
| `libmediandk` | `AMediaFormat`, `AMediaExtractor`, `AMediaCodec` (synchrone et par rappels), `AMediaMuxer` (MP4) pour les `.so` x86_64 et arm64 | e2e `process-native-media`, `-arm64` ; tests `mediandk_*` |
| OpenGL ES (ADR-014) | EGL10, EGL14, GLES 2.0 et 3.0, `GLUtils`, `SurfaceView` ; `libEGL`, `libGLESv2`, `ANativeWindow` natifs | e2e `process-gl-triangle`, `-texture`, `-egl14`, `-native`, `-native-arm64` |
| `NativeActivity` | application sans code Java : fenêtre, `AInputQueue`, `ALooper_pollOnce`, `AAssetManager`, `AConfiguration`, état gardé à la rotation | e2e `process-native-activity`, `-arm64` |
| Affichage | matrices des couches (`SurfaceView.setFixedSize`), activité visible sous une activité translucide, région transparente, images dans l'ordre, couches et images d'une fenêtre fermée rendues | e2e `process-permission-dialog`, `process-gl-*`, `process-nav-layers` |
| Windows | fenêtre, souris, clavier, presse-papiers (texte, images, fichiers), glisser-déposer, méthodes de saisie, notifications affichées | e2e `process-input`, `process-input-method`, `process-settings-compose-field`, `process-webview-input-method`, `process-mouse`, `process-webview-mouse`, `process-keyboard`, `process-clipboard`, `process-clipboard-pc`, `process-clipboard-files`, `process-clipboard-uri`, `process-drag`, `process-drag-between`, `process-deskclock-windows-notification` |

### 8.2 État exact des tests

- `main` compte **359 suites** en configuration complète (351 e2e) et **634 tests unitaires**. La CI
  Windows en voit **34** : ni le vrai framework, ni le GPU, ni le code Java d'hôte.
  Quand un test y plante, son étape « Crash » (`tools/ci-crash.sh`) nomme les fonctions de la pile.
  Pas de campagne complète sur GitHub : il y faudrait l'image d'Android, dont la licence interdit de donner une partie à d'autres, et
  le cache d'Actions se lit depuis les pull requests de n'importe qui (vérifié le 2 janvier 2027 ; le propriétaire décide de la suite).
  Seul ce que ce dépôt compile y est gardé d'une passe à l'autre (ccache).
- **Dernière campagne** (`ctest -j6`) : 359 sur 359 le 2 janvier 2027, 1368,36 s. Avant : 357 sur 359 le même jour (1340,31 s) : `e2e-process-device-answers`, un vrai défaut (`AuthService.getAuthenticatorIds` refusait avec un autre message que celui d'Android), et `e2e-process-uninstall-back`, qui supposait l'ordre des lignes de deux processus (corrigés, trois passages chacun). Avant : 341 sur 343 le même jour, 1318,21 s ; les deux échecs venaient des tests : `e2e-process-shared-user`, qui supposait l'ordre des lignes de deux processus, et `e2e-gaps-gms-profile`, dont la référence donnait la taille d'un exemple que `apkgen` écrit maintenant en entier (corrigés, trois passages chacun). Avant : 340 sur 341 le même jour (1386,62 s) : `e2e-net-gmscore-fcm`, un vrai défaut, arrivé avec l'attente sur les tubes de Java (une bibliothèque native qui demandait à ne pas attendre attendait quand même ; corrigé, trois passages). Avant : 330 sur 330 le même jour, 1399,91 s. Avant : 327 sur 327 le même jour, 1400,09 s. Avant : 326 sur 326 le même jour, 1555,49 s. Avant : 321 sur 323 le même jour, 1502,75 s (deux références de test, corrigées et rejouées : la liste des services de `e2e-host-probe`, et le port de `DnsServer`, `tests/unit/network_process.h` : Windows réserve des blocs de ports par protocole, `netsh int ipv4 show excludedportrange`). Avant : 311 sur 313 le même jour, 1320,15 s (`process-job-network`, référence corrigée ; `process-gmscore-add-account-single-process`, voir plus bas). Avant : 303 sur 303 le 29 décembre, et le même jour 300 sur 300, 281 sur 281, 279 et 280 sur 281, 274 sur 274, 268 sur 272 ; la veille : 260 sur 260, 258 sur 260, 246 sur 246, 236 sur 236, 232 sur 232, puis en remontant 228 sur 230, `process-playstore-add-account` et `process-gmscore-add-account`, dont la cause (la mort d'un processus jamais annoncée à celui qui l'appelle) est réparée. Un service ajouté à `SystemServer` change trois
  références : `host-services`, `host-platform` s'il y est sondé, et `host-probe`, qui les liste tous.
- `net-gmscore-fcm` (vrai serveur de Google) échoue parfois : 2 fois sur 17 le 28 décembre, « No service » au lieu de
  « Server: Connected ». Dans l'échec dont la trace est gardée, le processus principal de GmsCore plante quatre fois, une
  quinzaine de secondes après chaque départ : une de ses `IntentOperation` attend un résultat qui n'arrive pas (« Timed
  out: …[status=PENDING] » sur `GmsIntentOperationChimeraService-Executor`). Aucun plantage dans les dix traces réussies
  comparées. **Cause non trouvée** : il reste à savoir quel appel ne répond pas.
- `process-crash` échoue parfois sous charge : une ligne « cycle : MainActivity.onPause » de trop avant la fin du
  processus. Vu 1 fois sur 21 avec le code d'avant la position ; non corrigé.
- `process-gmscore-add-account-single-process` a échoué le 25 décembre, puis le 2 janvier par ce même plantage de GmsCore
  (« Timed out », 28 s après le départ) : avec un seul processus, il finit l'essai.
- Sous charge, des tests lents (GmsCore, MediaProvider, GoDroid) dépassent leurs délais. Relance-les
  seuls avant de conclure, et n'écris « vert seul » que pour ceux que tu as vraiment relancés.
- Ne lance pas `ctest` sous `timeout` : à l'échéance, `timeout` tue les programmes en cours et `ctest` les
  compte comme des échecs (code de sortie 143). Les tests unitaires partagent des dossiers temporaires à
  nom fixe : deux copies en même temps se gênent, sauf avec un `TEMP` différent. S'ils finissent sans leur
  dernière ligne, `AA_TEST_TRACE=1` écrit le nom de chaque test avant de le lancer.
- Dans un script d'entrée, un `sleep` de durée fixe avant une image attendue échoue un jour sous charge :
  `process-messaging-new` a échoué ainsi le 24 décembre (l'onglet « All contacts » vient en moins d'une
  seconde sur une machine libre, en 7 à 10 s sur une machine saturée, pour un `sleep 8000`). Écris
  `wait-pixel X Y #RRVVBB MS`, qui attend la couleur voulue et dit celle qu'il a vue si elle ne vient pas,
  ou `settle` quand l'écran finit par ne plus bouger. La couleur doit être exacte : un JPEG la décale souvent
  d'une unité, lis-la sur une image (`image probe`) au lieu de la recopier de la source.
- Une référence `GOLDEN` compare l'ordre des lignes. Ce qu'un autre processus écrit (« application : … »
  de MediaProvider) vient à son heure : donne-le à `UNORDERED <regex>` d'`aa_e2e`, sinon le test échoue un
  jour sous charge, comme `process-sound` le 25 décembre.
- `--frame-out` écrit son PNG sur un fil à lui, quatre fois par seconde au plus et toujours la dernière image
  avant une fin normale (`quit`, `System.exit`, fenêtre fermée). Il l'écrivait avant sur le fil qui lit les
  messages d'un processus enfant : pendant la roue d'attente du Play Store, les appels Binder de
  l'application attendaient jusqu'à 90 s derrière les images, et `process-playstore-sign-in` échouait de
  temps en temps. Une fin brutale (`_exit` natif, signal, processus tué) peut perdre la dernière image.

### 8.3 Ce qui n'est pas testé, ou pas vérifié

Rien ici ne doit être annoncé comme « fait » sans un essai.

- **Play Store** : deux applications installées à la main le 27 décembre (Gemini, Google Tasks). Pas essayés :
  une mise à jour, une désinstallation (elle marche hors du magasin, e2e `process-uninstall*`), un achat. Aucun e2e : il faudrait un compte.
- **Windows Hello** : la vraie invite n'a jamais été ouverte (`tools/dev/try-hello.sh`, puis `confirm` et `keys`, après l'avoir configuré
  dans Windows).
- **Gemini** : charge son contenu, mais un lancement a vu toutes ses requêtes expirer. Le défaut qui le bloquait est
  corrigé le 28 décembre (e2e `process-accounts-questions`), pas encore revu avec lui. Pas vérifié : une réponse à un message. La voix ne peut pas marcher (pas de micro).
- **Message FCM** : reçu le 28 décembre, une fois, application ouverte. Jamais essayés : application fermée, connexion tenue
  des heures. Pour recommencer : le `google-services.json` d'un projet Firebase dont l'application est `dev.anyandroid.fcm`,
  poussé dans `/data/local/tmp/google-services.json` (`fcm-demo`, sonde `FcmProbe`, image Google). Jamais dans le dépôt, ni
  lui, ni le jeton, ni le nom du projet.
- **Maps** : itinéraires, navigation et position jamais essayés. **YouTube** : son jamais écouté ; plein écran, compte et longue
  lecture jamais essayés. Tous deux sans compte, et sans e2e (réseau, contenu qui change). **Gmail** : la liste des messages s'affiche (27 décembre, à la main) ; rien d'autre.
- **Clic sur une notification Windows** : le code envoie le `contentIntent`, personne n'a cliqué.
- **Gallery2** : ses deux tests couvrent les photos. Jamais essayés : une vidéo, l'éditeur (`FilterShowActivity`,
  RenderScript), le partage, la suppression, un album de centaines de photos, une photo de plus de 12 Mpx.
- **Images** : un HEIF tourné par son conteneur, un WebP animé dans une vraie fenêtre (tests unitaires seulement ;
  le GIF a son e2e), `Movie` lu depuis une ressource.
- **MediaProvider** : l'analyse n'a servi qu'au démarrage, sur des photos ; ni la musique ou la vidéo posées
  ensuite, ni `MediaStore.createWriteRequest`, ni le sélecteur de photos.
- **GLES11, GLES31, GLES32 et les classes `Ext`** : liaisons générées, jamais appelées. GLES10 : seuls les
  tableaux de sommets et de couleurs, `glDrawArrays` et `glGetString` ont servi. La plupart des 150 de GLES30 n'ont
  jamais été appelées non plus.
- **Un vrai jeu en OpenGL ES natif** : aucun essayé. Des fonctions `gl*` natives, seules celles des deux
  échantillons ont servi ; celles propres à ES 3.1 et 3.2, jamais.
- **`NativeActivity`** : essayée avec notre échantillon, pas avec la vraie `android_native_app_glue` ni un
  moteur. Jamais appelés : `AInputQueue_preDispatchEvent` avec un clavier logiciel ouvert,
  `ANativeActivity_showSoftInput` et `hideSoftInput`, l'historique et les axes d'`AMotionEvent`,
  `AConfiguration_diff`, `match` et `isBetterThan`. Les messages Java d'un fil qui a un `Looper` Java ne
  terminent pas son `ALooper_pollOnce`.
- **Bibliothèques réelles chargées par `native load`** (GmsCore, Play Store, microG, Mapbox) : édition des
  liens et initialiseurs seulement, aucune de leurs fonctions n'a été appelée. Les fonctions de zlib, de
  `scanf` et de `regex.h` écrites pour elles ne sont appelées que par nos tests.
- **`libmediandk`** : essayée avec nos échantillons et les tests unitaires, jamais par WebRTC ni un vrai
  lecteur.
- **Encodeurs et `MediaRecorder`** (`media_encoder`, `video_input`, `media_recorder`). À savoir avant d'y toucher :
  l'encodeur HEVC de Windows laisse les registres MMX occupés, d'où `emms` après chaque appel (sinon tout calcul x87 du fil est
  faux) ; les images d'une surface d'entrée sont en NV12 quel que soit le format demandé (`Encoder::take_nv12`) ; `VideoInput`
  appelle son puits sur son propre fil, sans verrou, et avant la fin du flux il faut `expect_end()` puis
  `egl::core_finish_images()` sans le verrou du runtime, sinon la dernière image d'OpenGL peut manquer ; `MediaMuxer`
  accepte une piste vide à `stop`, `MediaRecorder` non. `AA_NO_MEDIA_FOUNDATION=1` simule un PC sans encodeur.
- **Caméra** : le droit est au service `media.camera` (un bail), les images se font dans le processus de l'application
  (`CameraDevice.java`), où sont ses surfaces. Les fils de la source et de Media Foundation ne touchent ni Java ni `Vfs`.
  Verrous de `libcamera2ndk` : celui de l'appareil, puis celui du runtime, jamais l'inverse. `callback_thread.h` est l'`ALooper` commun
  aux bibliothèques du NDK ; `camera_tags_generated.inc` vient de `tools/dev/gen_camera_tags.py`. Dans un essai avec un aperçu, `settle`
  n'aboutit jamais : attendre avec `wait-pixel`. Une fenêtre de dialogue qui se ferme prend encore des touchers (défaut
  antérieur, contourné dans `process-camera-demo`).
- **Objets d'OpenGL** : seul le contexte qui a créé un tampon le supprime (`Trash`, `gl_host.cpp`). Le fil qui relit les images
  le faisait aussi : des images étaient fausses après un changement de taille.
- **La table des descripteurs (`Vfs`) n'a pas de verrou à elle** : c'est celui du runtime qui la garde. Un fil de l'hôte qui
  écrit dans un fichier garde l'`OpenFile` (`Vfs::open_file`), jamais le numéro du descripteur (défaut trouvé en relisant
  `MediaRecorder`, dont les fils écrivent pendant que l'application ouvre des fichiers).
- **Réseau du PC** : les applications en suivent les changements, prouvé sur un réseau simulé (`AA_HOST_NETWORK`,
  `host_network.cpp`). Une vraie coupure n'a jamais été essayée : il faut le propriétaire pour débrancher.
- **Volumes** : lus dans le son mélangé, jamais écoutés à l'oreille ni comparés à un téléphone.
- **Mémoire partagée entre processus** : nomme-la d'après le fichier (SQLite, `mapping_base`) ou l'appareil
  (`device_process_id`), jamais d'après `host_area()`, qui est le dossier d'**un** paquet : deux paquets n'auraient pas la même.
- **Son natif** : vérifié sur les échantillons du mélangeur, jamais écouté sur une vraie sortie ni essayé avec un vrai
  jeu (Oboe, FMOD). La réduction de plus de deux canaux n'a pas été comparée à `audio_utils`.
- **Vidéo sur une `Surface`** : essayée avec nos échantillons seulement (H.264 8 bits), jamais avec un vrai lecteur
  (ExoPlayer, VLC). En 1920x1080, mesurée à 60 images par seconde pour une seule vidéo, sans autre charge.
  Aucun test automatique ne garde cette vitesse.
- **Textures externes** : une unité de texture n'a qu'une liaison pour `GL_TEXTURE_2D` et
  `GL_TEXTURE_EXTERNAL_OES`. Une application qui lie les deux à la même unité n'a que la dernière.
- **`AChoreographer`** : 60 Hz fixes, une seule échéance par image (Android en donne jusqu'à 7).
- **GPU** : la machine a une NVIDIA RTX 3050 et un AMD Radeon. Lequel a servi n'a pas été relevé ;
  aucun essai sur Intel. Aucune mesure d'images par seconde.
- **HEIF, ICO, HE-AAC** : sans échantillon de test. Le WebP ne dépend plus de Windows, mais n'a pas été essayé
  sur Windows Server hors de la CI.
- **`copyFrom(BLASTBufferQueue)`** : exercé par GoDroid et les tests GL seulement.
- **ARM64** : une faute dans une fonction de l'hôte (`memcpy(NULL, …)`) n'est pas un signal ; vitesse jamais mesurée
  sur une application. **ARM 32 bits** : non pris en charge.
- **Longue durée** : aucune exécution de plusieurs heures, mémoire non mesurée.

### 8.4 Travail non fusionné et dossiers de la machine

| Dossier | Branche | Contenu | Que faire |
|---|---|---|---|
| `C:\AnyAndroid` | `main` | l'arbre principal (jonction vers `Downloads\AnyAndroid-main (1)\AnyAndroid-main`), construction `build-aa` | travailler ici |
| `C:\aa-cli` | `dev-cli` | le deuxième agent (§3), sa construction dans `C:\aa-cli\build` ; ses commits sont repris dans `main` par lot, après relecture | garder ; y écrire seulement quand il est arrêté |
| `C:\aa-perf` | `dev-perf` | fusionné dans `main` le 24 décembre (`dev-perf-avant-rebase` garde l'original) | supprimable |
| `C:\aa-gl3` | `dev-gl3` | rien : l'agent a été arrêté pendant la première construction ; GL3 a été fait dans `main` | supprimable |
| `C:\aa-dev` | `dev-egl14` | déjà dans `main` | supprimable |

**Accélération fusionnée le 24 décembre.** 66 % du démarrage de DeskClock passaient à ouvrir les modules
APEX (décompression, CRC), pas dans l'interpréteur. Mesures refaites, trois paires alternées, machine au
repos : première image de `basic-activity` de 20,8-21,7 s à 8,4-9,3 s (image identique octet pour octet) ;
DeskClock jusqu'à `onResume` de 13,6 s (23,2 s au premier lancement) à 5,8 s. La décompression neuve rend
les mêmes octets et les mêmes erreurs que l'ancienne sur 1,2 million de flux, la plupart abîmés. À savoir
en touchant à l'interpréteur : `Insn::ic_*` suppose qu'une classe n'est jamais déchargée et que
`vcache`/`overrides` ne sont jamais invalidés ; `Runtime::array` suppose que seul `new_array` crée un objet
d'une classe tableau. Pour profiler : `tools/dev/sample.cpp`.

**Modules APEX décompressés, gardés d'un lancement à l'autre (24 décembre).** DeskClock jusqu'à `onResume` : de
5,7 s à 3,9 s (trois paires alternées ; 7,9 s au lancement qui remplit le cache), sortie identique.
Le cache est dans `%LOCALAPPDATA%\AnyAndroid\apex` (431 Mo pour la GSI, un dossier par image), partagé par
tous les `--data-dir` ; `--apex-cache <dossier|none>` le déplace ou l'enlève. Les tests ont le leur dans
`build-aa/apex-cache`. Un module gardé est relu et vérifié (taille, CRC-32) une fois, puis seulement si sa taille ou
sa date change ; abîmé, il est refait. Une image inutilisée depuis 30 jours perd le sien
([ADR-005](adr/ADR-005-systeme-de-fichiers-virtuel.md)).

**Démarrage, suite (25 décembre).** DeskClock jusqu'à sa première image, trois paires alternées, machine au
repos : de 3,9 s à 1,83 s (8,5 s au premier lancement d'un exécutable neuf, que l'antivirus lit en entier : jette
la première mesure). Mémoire engagée au plus haut par les deux processus : de 2 268 à 1 020 Mio. Images et sorties
identiques avant et après pour DeskClock, `basic-activity` et `platform-demo`. Ce qui a été fait :
- inodes, répertoires et liens de l'image lus une seule fois (`runtime/image/filesystem.*`) ;
- archives d'amorçage projetées en mémoire et DEX analysés en parallèle (`common/mapped_file.*`,
  `common/parallel.h`). Tant qu'un processus tourne, Windows refuse donc de remplacer les `.jar` de `--bootclasspath` ;
- pas de collecte pendant les dix premières secondes d'un processus, sauf si le tas grossit trop
  (`ro.gc_startup_ms`), comme `Heap::PostForkChildAction` d'ART ;
- processus principal préparé pendant que `system_server` démarre (ADR-011, P6 ; `--no-prepared` pour comparer) ;
- CRC-32 des modules gardés et locales des polices : calculés seulement quand il le faut.

Profil refait ensuite (trois lancements, fils principaux) : 92 % des échantillons passent par l'interpréteur,
45 % sous une initialisation de classe ; 13 % de `system_server` cherche encore des chemins (`Vfs::resolve`), et
l'application attend un autre processus 10 % du temps. Outils : `tools/dev/sample.cpp`, `exec --profile`. Une mesure
de vitesse prise pendant qu'autre chose compile ne vaut rien.

Les autres dossiers `build-*` de l'arbre principal (`build-extract`, `build-media`, `build-perm`,
`build-exec`, `build-clip`, `build-arm64`…) sont des constructions d'agents terminés, ignorées par git.

`C:\aosp\appdata-playstore` contient **la session Google connectée du propriétaire** : ne jamais la
supprimer, la copier, la commiter ni s'en servir dans un test automatique.

### 8.5 Défauts connus

1 à 4 : corrigés le 24 décembre (extensions EGL sans leur code, `glGetIntegerv` dans un tampon, tailles des
tableaux GL, sommets côté client ; et un cinquième trouvé en route : les tableaux de sommets d'OpenGL ES
1.x levaient toujours une exception). Ce qu'il faut en savoir :
- `tools/dev/gen_gles.py <framework.jar> <dossier core/jni d'AOSP>` régénère les 9 fichiers
  `gles*_generated.inc` avec les vérifications lues dans `android_opengl_GLES*.cpp` (`android-17.0.0_r1`,
  à fournir : ces sources ne sont pas dans le dépôt).
- AOSP compte un tableau en éléments mais un tampon en **octets** (particularité de `getPointer`), et ne
  vérifie pas tout. Là où le pilote toucherait plus que ce que l'application a donné, `Items`
  (`framework_gles.cpp`) passe une copie complétée de zéros et ne réécrit que ce qui existe. Un
  `java.nio.Buffer` de pixels trop petit (`glReadPixels`, `glTexImage2D`) n'est pas vérifié, comme sur
  Android.
- `eglCreateSync` attend le pilote (`glFinish`) : la barrière est signalée dès sa création.
  `eglPresentationTimeANDROID` donne l'heure à une `SurfaceTexture` ; une fenêtre montre l'image tout de suite.
  Images EGL et `HardwareBuffer` : faits le 28 décembre, par copie.

5. ~~Framebuffers de `resize_surface` jamais libérés~~ : corrigé le 24 décembre.
6. ~~MediaProvider échoue sur « FOREIGN KEY constraint failed » (787) en planifiant une tâche
   `androidx.work`~~ : corrigé le 25 décembre. Un `byte[]` vide était écrit `NULL` dans une colonne `NOT NULL` :
   `INSERT OR IGNORE` ignorait la ligne, et la suivante perdait sa clé. Reste, quand MediaProvider analyse deux
   fois le volume interne, un « UNIQUE constraint failed: files._data » qu'il rattrape.
7. **`TextureView`** ne peut rien afficher : elle exige le rendu matériel des vues, que l'ADR-006
   remplace par du logiciel. Il faut une décision, pas un correctif.
8. ~~**`MediaCodec`** : le décodage tient le verrou global~~ : corrigé le 28 décembre, pour `AMediaCodec` aussi ;
   `flush`, `stop` et `release` attendent la fin du décodage en cours.
9. **Permissions** : SMS et journal d'appels impossibles à accorder ; « Only this time » vaut un accord
   permanent ; révoquer n'arrête pas l'application.
10. **Descripteurs surveillés** par sondage toutes les 10 ms, faute d'`epoll`.
11. **Exécutables** : toute application peut lancer un ELF de ses données ; Android l'interdit depuis
    l'API 29 (W^X).

### 8.6 Relevé antérieur (octobre à mi-décembre) et étiquettes

Étiquettes de `HandleTable` : liste complète à la fin de ce §8.6, **suivante : 0x115E**.

- G0-G2 : runtime Dalvik complet, threads, GC, JNI, libcore d'AOSP réelle, VFS, images.
- G3/J0-J2 : DEX d'hôte (javac + D8), `ServiceManager` local, vrais `PathClassLoader`.
- G3/J3 (fait le 12 décembre ; G3 terminée) : services `package` (vrai `PackageParser`), `permissionmgr`, `window`,
  `display` (1080×1920, 420 dpi, 60 Hz), `input_method`, `accessibility`, `activity_task`,
  `activity` (`getContentProvider`), `content` (`ContentService` d'AOSP : arbre
  d'observateurs, `notifyChange` ; e2e `host-services`), `alarm` (comptabilité
  d'`AlarmManagerService`, sans livraison ; e2e `host-services`) et le fournisseur `settings`
  (`SettingsProvider`, vrai `ContentProvider` du framework, en mémoire).
- **G3/J4 (fait)** : `aa.host.Launcher` crée l'`Application` puis `MainActivity` de
  `samples/basic-activity` ; `onCreate` (vues, `setContentView`, décor, `Toolbar`, icône
  adaptative), `onStart`, `onResume`, « activité au premier plan ». Test `e2e-launch`.
- **G3/J5 (fait)** : démarrage par les vrais gestionnaires (`ProcessLauncher` et `ActivityThread`),
  `ClientTransaction`, traversée de `ViewRootImpl` et publication de la première image.
- **G3/J6 (fait)** : moteur de texte et shaping complets : FreeType 2.13.2 + HarfBuzz 10.2.0 + minikin d'AOSP,
  `Paint` de mesure, `MeasuredText`, `LineBreaker` et shaping direct avec `TextRunShaper` et `PositionedGlyphs` (table 0x1129).
- **G3/J7 (fait)** : moteur 2D logiciel avec `SkiaCanvas` HWUI sur Skia AOSP et dessin dans la surface.
  Rotations 3D de `RenderNode` avec projection de caméra `Sk3DView` (`rotateX`, `rotateY`, `rotateZ`),
  tracé direct de glyphes `BaseCanvas.nDrawGlyphs`, et AGSL complet (`RuntimeShader` et `RuntimeColorFilter`).
- **G3/J8 (fait)** : affichage dans une fenêtre Win32 (`exec --window`) ; répartiteur d'entrées
  (`input_dispatcher.cpp`, `input_routing.cpp`) fidèle à InputDispatcher, avec la liste des
  fenêtres tenue par l'hôte (`InputWindows`) ; natives `KeyCharacterMap`, `KeyEvent`,
  `MotionEvent`, `InputChannel`, `InputEventReceiver` ; scripts d'entrées (`exec --input`,
  `--trace-input`). Tests `e2e-process-input` (deux clics, « Clics : 2 ») et `e2e-process-back`.
- **G3/J9 (fait)** : toasts faits (`NotificationService`, file de
  NotificationManagerService, `ToastPresenter` du framework ; e2e `process-toast` et
  `process-toast-end`). `WindowService` fait comme WMS : cadres par le vrai
  `WindowLayout.computeFrames`, une couche par fenêtre sous laquelle la surface créée par
  `ViewRootImpl` (hors de l'arbre, `NOT_ADD_TO_ROOT`) est rattachée, couche par
  `WindowPolicy` (transcription de `getWindowLayerFromTypeLw`), voile de `Dimmer`. Le pont compose
  l'arbre des couches comme SurfaceFlinger (`framework_surface.cpp`, `layers_to_draw`) ;
  `--log-level debug` écrit chaque composition (« compositeur »). Navigation vérifiée
  (`ActivityTaskService` : `startActivity`, `finish`, BACK ; e2e `process-nav` et
  `process-nav-back`) ; BACK sur l'activité racine passe la tâche en arrière-plan comme
  `shouldMoveTaskToBack`. Dialogues vérifiés (`AlertDialog`, voile, clic, BACK, focus ; e2e
  `process-dialog`, `-answer`, `-back` sur l'exemple `dialog-demo`) ; natives `Interpolator`
  (`framework_interpolator.cpp`, port de `SkiaInterpolator`). Popups,
  `startActivityForResult`, modes de lancement, rotation et changements de configuration, plusieurs
  tâches faits le 10 décembre (e2e `process-menu`, `process-result`, `process-launchmode`,
  `process-rotation`, `process-tasks`).
- **Densité** : la configuration globale est calculée comme
  `DisplayContent.computeScreenConfiguration` (`DisplayService.computeScreenConfiguration` :
  420 dpi, 411 × 731 dp, écran tactile, sans clavier physique) et `ro.sf.lcd_density` vaut 420.
  Avant le 23 octobre tout était dessiné à 160 dpi ; les sondes des e2e ont été refaites.
- Natives graphiques fidèles à HWUI/Skia : `Paint`, `RenderNode` (magasins de propriétés),
  `Path` (modèle `SkPath`, `approximate`), `PathParser` (SVG, arcs en coniques), `Matrix`
  (`SkMatrix`), `Canvas` (Skia AOSP), `Region` (`SkRegion`),
  `VectorDrawable` (arbre), `Font`/`FontFamily`/`Typeface` (minikin), images (PNG, 9-patch,
  `Bitmap`, `ImageDecoder`).
- Correctifs de fond récents : horloge monotone unique et **attentes précises** (minuteur haute
  résolution, la CI Windows mesurait 14 ms par attente de 1 ms) ; `unlink`/`rename` POSIX dans
  le bac à sable ; `ServicesProbe` vérifie que chaque méthode de service surcharge bien
  l'interface réelle.
- **Permissions d'exécution** (23 décembre) : une permission dangereuse d'une application hors
  de l'image (API 23 ou plus) part refusée ; `requestPermissions` lance le vrai
  `PermissionController` de l'APEX `com.android.permission` dans son processus, sa boîte accorde
  ou refuse pour de bon (`RuntimePermissions`, fichier `runtime-permissions.xml` du module).
  Pièges : sans `scheduleEnterAnimationComplete` (envoyé à `activityResumed`),
  `GrantPermissionsActivity` avale tous les touchers ; il lui faut les services `role` et
  `ecm_enhanced_confirmation` ; le cache `package_info_cache` de chaque processus doit être
  invalidé à chaque changement (`SystemCaches.invalidate`). `--frame-out` garde désormais la
  dernière image par numéro (deux compositions simultanées pouvaient écrire l'ancienne en
  dernier). Les applications installées qui ne sont pas de l'image (microG compris) n'ont plus
  leurs permissions d'exécution d'office. e2e `process-permission-dialog`, `-allow`, `-restart`
  (option `DATA_OF` d'`aa_e2e` : relance sur les données d'un autre test), `-deny`.

Étiquettes de `HandleTable` déjà prises (uniques, vérifiées par `check_handle_kinds.cmake`) :
0x1101 ColorSpace, 0x1102 RenderNode, 0x1103 Paint, 0x1104-0x1108 polices, 0x1109 Path,
0x110A Matrix, 0x110B Bitmap, 0x110C NinePatch, 0x110D ImageDecoder, 0x110E PathParser.PathData,
0x110F Canvas, 0x1110 Region, 0x1111 RegionIterator, 0x1112 VectorDrawable, 0x1113 String,
0x1114 Layer, 0x1115 Transaction, 0x1116 Receiver, 0x1117 Channel, 0x1118 InputReceiver,
0x1119 Setter, 0x111A Builder, 0x111B Measured, 0x111C LineBreakerConfig, 0x111D LineBreakResult,
0x111E BufferQueue, 0x111F NativeSurface, 0x1120 Fence, 0x1124 MaskFilter, 0x1125 PathEffect,
0x1126 KeyCharacterMap, 0x1127 MotionEvent, 0x1128 RuntimeShader.shader_builders, 0x1129 PositionedGlyphs,
0x112A Interpolator, 0x112B NativeBN (BIGNUM de BigInteger), 0x112C TextStream (fopen0 de
UnixNativeDispatcher), 0x112D interpolateurs natifs de HWUI (`NativeInterpolatorFactory`), 0x112E
ensembles d'animateurs d'`AnimatedVectorDrawable`, 0x112F `PropertyValuesHolder`, 0x1130 connexions SQLite, 0x1131 instructions SQLite, 0x1132
`CursorWindow`, 0x1133 `VelocityTracker`, 0x1134 `MediaPlayer`, 0x1135 analyseurs Expat (`ExpatParser`), 0x1136 jeux d'attributs Expat. Hors de cette plage : 0x0b01 DirStream (opendir de sun.nio.fs), 0x0c01 EvpMdCtx
(condensés), 0x0e01 DexSet (DexFile). 0x1137 `CanvasProperty`, 0x1138 `HardwareRendererObserver`, 0x1139 `PathMeasure`, 0x113A `MediaCodec`, 0x113B `MediaExtractor`, 0x113C contextes EGL, 0x113D surfaces EGL, 0x113E `AudioTrack`, 0x113F `SoundPool` (avant le 23 décembre : 0x1135 et 0x1136, en double avec Expat, que `check_handle_kinds` ne voyait pas). 0x1140 barrières EGL, 0x1141 `BitmapRegionDecoder`, 0x1142 `SurfaceTexture`, 0x1143 `AnimatedImageDrawable`, 0x1144 `Movie`, 0x1145 `Picture`, 0x1146 `PathIterator`, 0x1147 `RenderEffect`, 0x1148 `RenderNodeAnimator`, 0x1149 axes des polices variables, 0x114A archives de `StrictJarFile`, 0x114B leurs parcours, 0x114C `HardwareBuffer`, 0x114D `EGLImage`, 0x114E `MediaMetadataRetriever`, 0x114F `ToneGenerator`, 0x1150 `ImageReader`, 0x1151 ses images, 0x1152 `ImageWriter`, 0x1153 ses images, 0x1154 `MediaMuxer`, 0x1155 `AudioRecord`, 0x1156 `MediaRecorder`, 0x1157 `CameraMetadataNative`, 0x1158 images de la caméra, 0x1159 leurs sorties, 0x115A appareils de `libcamera2ndk`. 0x115B `SensorManager` (un par paquet), 0x115C ses files d'événements, 0x115D `HostPrinters.Document`. **Suivante : 0x115E.**

## 9. Prochaines étapes, dans l'ordre

1. ~~**Démarrage, suite**~~ : profil refait et coûts évitables retirés le 25 décembre (§8.4) ; le processus
   principal préparé d'avance tient lieu d'image préchargée des classes, qui demanderait de figer le tas et les
   statiques dans un fichier (à reprendre avec le point 10, si l'interprétation cesse de dominer).
2. ~~Défauts 1 à 4 du §8.5 (EGL et GLES)~~ : faits le 24 décembre.
3. **GL3** (ADR-014) : ~~`libEGL.so`, `libGLESv2.so` et `ANativeWindow` pour le code natif, puis
   `NativeActivity`~~ : faits le 24 décembre. Reste son critère : un jeu d'F-Droid qui dessine en GLES
   (téléchargement à demander au propriétaire). D'ici là, ce que les vraies bibliothèques de GmsCore, du
   Play Store et de microG demandent encore se réduit à `libdataloader.so` (une bibliothèque du Play
   Store) ; `anyandroid native load <apk>` donne la liste complète pour une autre application.
4. ~~**GL4** : Gallery2 en e2e, relecture asynchrone des images~~ : faits le 25 décembre.
5. ~~**`SurfaceTexture`**, sortie vidéo de `MediaCodec` et d'`AMediaCodec` sur une `Surface`~~ : faits le
   25 décembre, puis la vidéo de `MediaPlayer` et de `VideoView` (`file_player.cpp`).
6. **G4** : `libandroid` et `libmediandk` complètes (§8, « Pour reprendre »), fautes dans les fonctions de l'hôte, `dlclose`
   et un espace de noms par chargeur de classes (il y en a un par application et par module de l'image), état AF_UNIX entre processus.
7. **Média** : extracteur MPEG-2 TS (MP4, MP3, Ogg, WAV, FLAC, Matroska et WebM sont faits), pistes et fragments chiffrés, encodeurs AMR WB et Opus, écriture Ogg et WebM ; dans `MediaPlayer`, décodage au fil de l'eau, vitesse de lecture,
   sous-titres et flux réseau.
8. **Dessin** : le chemin accéléré d'Android en logiciel (coins arrondis, ombres, révélations, effets ; RESTE-A-FAIRE §2.3), qui se voit dans
   toute application récente. **Intégration** : actions et icônes des notifications, plusieurs fenêtres.
9. **Permissions** : défaut 9 du §8.5, rôles et octrois par défaut des paquets de l'image, écran de
   réglage des permissions d'une application.
10. **Vitesse de fond** : mesurer d'abord le débit de l'interpréteur et la mémoire sur une application
    lourde (jamais fait), puis un JIT x86_64 ou une compilation à l'avance.
11. **Matériel** : vrais capteurs à essayer par le propriétaire (position, caméra, capteurs et vibreur faits) ; puis Vulkan et
    l'accessibilité (pont vers UI Automation).
12. **Tests** : l'échec d'allocation de `RegisterStack::take` (corrigé dans `249d0d4`) n'a pas de test ;
    la CI Windows n'exécute pas le vrai framework (il faudrait un exécuteur auto-hébergé, décision du
    propriétaire) ; `tools/progress.py` a ses chiffres codés en dur.

Le détail, l'effort estimé et les risques de chaque sujet sont dans [RESTE-A-FAIRE.md](RESTE-A-FAIRE.md)
§2 et §4. **L'ordre du travail est celui d'ici**, pas celui de son §3, plus ancien.

**Avec le propriétaire** (compte) : revoir Gemini, dont le blocage est corrigé (RESTE-A-FAIRE §2.2) ; Maps et YouTube avec un
compte. Le message FCM, critère de sortie de G5, est reçu depuis le 28 décembre.

**Décisions du propriétaire** : licence du projet, lanceur et installateur, isolation par AppContainer,
rendu matériel des vues (`TextureView`), ARM 32 bits, téléchargement d'ANGLE.

Pourcentages : G0 à G3 100 %, G4 95 %, G5 77 %, total ≈ 94 % (94,15 calculés, arrondis vers le bas). OpenGL, le média et la vitesse ne comptent dans
aucune étape.

### 9.1 Historique détaillé des étapes (jusqu'au 23 décembre)

Ce qui suit est le journal des étapes, avec les pièges rencontrés. Pour l'ordre du travail, seule la
liste ci-dessus fait foi : une « suite » annoncée ci-dessous est souvent déjà faite.

1. **J10** : un exemple en Java sur les widgets du framework (listes ;
   `startActivityForResult`, modes de lancement, `PendingIntent` d'activité et menus faits le
   10 décembre, e2e `process-result`, `process-launchmode`, `process-pending`, `process-menu`), puis une vraie application de la GSI affichée et utilisable.
   **`Music` ne convient plus** : dans l'image d'Android 17 elle n'a aucune activité de
   lancement (seulement `MusicPicker`, qui lit MediaStore, et `AudioPreview`, qui demande le
   moteur média). La cible est **DeskClock** (lanceur, aucune bibliothèque native). État au
   7 décembre : `DeskClockApplication.onCreate` passe `RingtoneModel` (service `content`) et
   `TimerModel` (service `alarm`) et `ShortcutController` (services `user` et `shortcut`,
   enregistrés sans méthode : DeskClock n'en appelle encore aucune) ; `DeskClock.onCreate`
   gonfle ses icônes animées (natives de construction d'`AnimatedVectorDrawable` et
   `NativeInterpolatorFactory`) ; `onStart` passe (canaux de notification, `NotificationChannels`
   d'après `PreferencesHelper`, caches invalidés par `SystemCaches` comme `system_server`) ;
   `onResume` passe (vues d'octets des `VarHandle`, pour `UUID.toString`), les `VectorDrawable`
   sont dessinés (`VectorDrawable.nDraw`, d'après `VectorDrawable.cpp`) : **DeskClock s'affiche**
   (onglets, heure, date, bouton flottant ; e2e `process-deskclock`, APK extrait de l'image par
   la fixture `e2e-gsi-apps`), icônes comprises (un `moveTo` suivi d'un `moveTo` remplace
   désormais le point, comme le `SkPathBuilder` d'Android 17 : deux `move` consécutifs faisaient
   rejeter tout le chemin par Skia). Les fournisseurs de l'application sont installés au
   démarrage (`queryContentProviders`, comme `generateApplicationProvidersLocked`) et l'utilisateur
   0 est démarré et déverrouillé (`UserService`). SQLite est en place (`framework_sqlite.cpp`,
   `framework_sqlite_vfs.cpp`, e2e `host-sqlite`) : `ClockProvider` crée `alarms.db` avec ses deux
   alarmes par défaut. **Usage** : un toucher sur ALARM affiche la liste des alarmes lue dans
   la base (e2e `process-deskclock-alarms` ; `VelocityTracker` porté de libinput). Les interrupteurs
   s'affichent (9-patch remis dans l'ordre d'octets de l'appareil), ainsi que l'icône « + » du bouton
   flottant (PNG en gris sur 1 bit avec tRNS : le décodeur lit toutes les profondeurs et l'Adam7).
   **Création** : « + », 7 et 00 sur le cadran du `TimePickerDialog`, AM puis OK ajoutent une alarme
   7:00 activée, en tête de liste (e2e `process-deskclock-new-alarm`, toucher par toucher) ;
   `ActivityService` crée les `PendingIntent` (port de `PendingIntentController`) et `String.format`
   passe par le `java.util.Formatter` de libcore. Restent : la livraison des alarmes (envoi des
   `PendingIntent` : `IIntentSender.send`, démarrage de service, diffusions),
   `registerReceiverWithFeature` (non implémenté) et le fournisseur `media` (sonneries).
   **Réglages** : le chevron déplie une alarme (Répéter, jours, sonnerie, libellé, supprimer ;
   e2e `process-deskclock-expand-alarm`). La sonnerie s'affiche « Unknown » : `MediaPlayer`
   (`framework_media_player.cpp`) se comporte comme sans serveur multimédia, toute source est
   refusée (`IOException`, status=0x80000000). Le `SettingsProvider` de l'hôte est attaché avec le
   contexte système (`ActivityThread.currentSystemContext()`, nul sans `ActivityThread`, comme dans
   `ServicesProbe`) et porte `openFile` d'Android 17 (seuls les caches de sonnerie sont des
   fichiers ; aucun n'existe sans fournisseur `media`). Les e2e peuvent chercher un motif dans le
   journal de l'application (`ERROR_MATCH`, sortie d'erreur).
   **Chronomètre et minuteur** : ils démarrent et tournent (e2e `process-deskclock-stopwatch` et
   `process-deskclock-timer`, avec `sleep` car l'écran ne se stabilise pas pendant qu'ils tournent).
   **Fin d'un minuteur** : `AlarmService` livre l'alarme à l'heure (fil « AlarmManager »), le
   `PendingIntent` de service démarre `TimerService` (`ActiveServices`), qui expire le minuteur et
   prend un verrou de réveil (`PowerService`) ; e2e `process-deskclock-timer-expired` (l'anneau d'un
   minuteur expiré clignote : non sondé). Il a fallu corriger `Runtime::park` : un fil réveillé
   reprend le GIL compté parmi ses attentes (`lock_gil_counted`), sinon un fil UI qui dessine sans
   cesse ne le cède jamais. **Service au premier plan** : `startForeground` est porté
   (`ActiveServices.setServiceForeground` : permission, types du manifeste, `ForegroundServiceTypePolicy`
   du framework interrogée par uid grâce au service `platform_compat`) et sa notification est publiée
   par `NotificationService` (publication, mise à jour, annulation, liste, canal absent, drapeau FGS
   réservé aux services ; e2e `host-services` et `process-deskclock-timer-expired`). Les notifications
   ne s'affichent pas : pas de barre d'état (SystemUI). **Diffusions** : `BroadcastQueue` (port réduit de
   `BroadcastController` et `BroadcastQueueImpl` : enregistrement avec RECEIVER_EXPORTED/NOT_EXPORTED,
   diffusions protégées lues dans le manifeste de framework-res, collantes, ordonnées avec résultat et
   abandon, récepteurs du manifeste, diffusions implicites refusées aux récepteurs du manifeste,
   `PendingIntent` de diffusion ; exemple `broadcast-demo`, e2e `process-broadcast`). Le système
   émet `BATTERY_CHANGED` (collante, état réel de l'alimentation du PC) et `TIME_TICK` chaque
   minute (10 décembre, `SystemBroadcasts`) ; pas encore TIME_SET, TIMEZONE_CHANGED,
   LOCALE_CHANGED, SCREEN_ON/OFF, BOOT_COMPLETED. Les `PendingIntent`
   d'activité sont faits (10 décembre, e2e `process-pending`). Son : `AudioTrack`, la sortie audio et `MediaPlayer`
   (WAV, Ogg Vorbis) faits (10 décembre, e2e `process-sound`) ; la sonnerie de DeskClock joue
   (e2e `process-deskclock-timer-expired`). `MediaCodec` décode AAC et H.264 sur Media Foundation
   (23 décembre, `framework_media_codec.cpp` sur `media_codec_mf.cpp`, e2e `host-media-codec` ;
   sauté sans Media Foundation, `AA_NO_MEDIA_FOUNDATION=1` pour le reproduire) ; `MediaExtractor`
   lit MP4 et ADTS (23 décembre, `media_extractor.cpp` d'après `MPEG4Extractor`, `AACExtractor` et
   `NuMediaExtractor` d'`android-17.0.0_r1`, natives dans `framework_media_extractor.cpp`, e2e
   `host-media-extractor`, `host-media-extractor-decode`, `process-media-player-aac`) et
   `MediaPlayer`/`SoundPool` jouent l'AAC par lui ; la sortie sur une `Surface` est faite (25 décembre). Relancer : `exec --trace-services … DeskClock.apk aa.host.ProcessLauncher
   com.android.deskclock --until-resumed` (APK extrait de `/system/product/app/DeskClock`). Les motifs de césure `.hyb` et le pilotage déterministe des tests sont à concevoir
   sur l'horloge commune (`common/clock.h`).
2. **G2 terminée** (10 décembre) : `libcore natives --libcore-only` à 0 native manquante (1003
   liées). Derniers ajouts, chacun vérifié par une ligne de `e2e-host-libcore` : `chmod` et refus
   d'un DEX inscriptible (« setReadOnly, chmod, unlink », « DexClassLoader, DEX inscriptible »),
   finaliseurs sur le vrai `FinalizerDaemon` (« finaliseurs »), SAX sur Expat 2.7.1
   (`runtime/third_party/expat`, lignes « SAX… »), `WatchService` sur un inotify émulé par le VFS
   (`vfs/inotify.h`, « WatchService », test unitaire `vfs_inotify_events`), FIFO de `mkfifo`
   (`open_path`, `libcore_net.cpp`, « mkfifo »). Les fils virtuels sont **désactivés dans
   Android 17** (drapeau figé `virtual_thread_impl_v1` à `false`, `kIsVirtualThreadEnabled` d'ART) :
   leurs natives lèvent `InternalError` là où ART avorte, `setCurrentThreadNative` est réelle
   (« fils virtuels d'Android 17 », « setCurrentThreadNative »). Si une version future active le
   drapeau, la piste reste un fil de l'hôte par continuation, avec passage de main au `yield`.
   Limites connues, écrites dans STATUS : `SoftReference` gardées,
   pas de `FinalizerWatchdogDaemon`, inotify sans `IN_ACCESS`/`IN_OPEN`/`IN_CLOSE_*`, FIFO entre
   les fils du processus seulement. Après chaque changement de couverture, régénérer
   `docs/compatibility/libcore-natives.txt` (lu par `tools/progress.py`) avec la commande exacte.
3. **G4 : code natif** : chargeur ELF et bionic. J1 à J4 faits le 11 décembre (`runtime/elf` :
   `Library`, `Linker` ; tests `elf_*` sur des `.so` que clang et lld compilent depuis
   `tests/native/elf`). J5 fait le même jour (`runtime/bionic` : `bionic::lookup` est l'hôte du
   `Linker`, `bionic::is_system_library` son `HostLibrary`, `bionic::attach` lui donne le VFS, le
   `Linker`, le puits de liblog et le gestionnaire fatal ; tests `bionic_*`). Pièges : GCC sait
   `__builtin_sysv_va_start` dans une fonction `AA_SYSV` mais plante sur `va_arg` d'un `__float128`
   (le `long double` d'Android x86_64) : les `va_list` se lisent par `SysvVaList` (`internal.h`) ;
   les shims appellent le VFS sans verrou (sa table de descripteurs n'est protégée que par le
   verrou global du runtime) : J6 doit appeler le code natif en respectant ce verrou ou protéger
   le VFS. J6 et J7 faits le 12 décembre : `framework-bridge/native_libraries.cpp` (le `Linker`
   du processus, `load_native_library`, la résolution `Java_` branchée par
   `Runtime::set_native_method_resolver`), `Process::locked` des shims sur `rt::NativeAccess`
   (`jni.h` : reprend le GIL comme une fonction JNI, réentrant), `LayoutOptions::native_libs`
   (`lib/x86_64` de l'APK, rempli par `exec`). `nativeLoad` ne passe au `Linker` que les chemins
   sous `/data` : le framework charge lui-même `libstats_jni`, `libframework-connectivity-jni`…,
   dont le pont fournit les natives, et qui doivent continuer à réussir sans effet. e2e
   `process-native-lib`. J8, l'essentiel fait le 12 décembre : `runtime/elf/elf_tls.cpp` (accès
   `%fs` corrigés vers le TEB à leur première faute par un gestionnaire VEH, TLS ELF par
   `__tls_get_addr`) ; piège : ses registres sont des statiques jamais détruites, car les
   destructeurs de `Library` les touchent à la sortie après les statiques locales construites
   plus tard (sinon `0xc0000374`, corruption du tas). J8 fini le même jour : TLS d'une autre
   bibliothèque, initial-exec refusé comme bionic, `anyandroid native load <apk|.so> [--lib a.so,b.so]
   [--call f]` pour mesurer un vrai `.so` ; entrée de test facultative `AA_MICROG_GMS` (GmsCore de
   microG : `libc++_shared.so` réel, e2e `native-load-libcxx` et `native-cxx-exceptions`). Shims
   ajoutés pour libc++ : `runtime/bionic/locale.cpp` (locales, caractères larges, `strftime`),
   `scan.cpp` (`sscanf`, `swprintf`), répertoires et chemins dans `files.cpp`. Fils, sockets et
   `mmap` faits le même jour (`pthread.cpp`, `net.cpp`, `mman.cpp` ; e2e `native-load-conscrypt`).
   Piège corrigé : `AA_SYSV_VA_START` doit faire échapper l'adresse du `va_list` (asm vide), sinon
   GCC ne sauve aucun registre d'argument (aucun `va_arg` visible) et un shim variadique lit des
   valeurs au hasard selon l'optimisation. `epoll`, `eventfd`, `timerfd` et `ALooper` faits le
   18 décembre pour Cronet (voir G5). Suite : signaux délivrés (`sigaction` garde seulement la
   disposition), `libjnigraphics` et le reste de `libandroid`, puis les `.so` ARM. L'[évaluation d'ANDROWIN](evaluations/ANDROWIN.md)
   décrit ntdroid (ART réel dans un processus Windows par interception d'appels système) : c'est
   la référence pour un **processus hôte isolé** dédié au code natif ; l'option « ART réel à la
   place de notre interpréteur » est archivée.
4. **G5 : microG**. Fait le 9 décembre : service `account` (`AccountService`, port réduit
   d'`AccountManagerService` : bases `accounts_ce.db`/`accounts_de.db` d'`AccountsDb` sous
   `/data/system_ce/0` et `/data/system_de/0`, montés par le VFS ; authentificateurs lus comme
   `AccountAuthenticatorCache` ; visibilité de `resolveAccountVisibility` ; e2e `host-services`).
   GmsCore affiche « microG Settings » et « Google Accounts » ; Play Store de microG passe
   `WorkAppsActivity` (vérifié à la main, STATUS.md « microG »). Faits ensuite : services liés
   (`ActiveServices.bindService`, e2e `process-bind`) et sessions d'authentificateur
   (`AccountService.Session`, e2e `process-accounts` ; `apkgen` compile `res/xml`). Restent, dans
   l'ordre (les services `appops`, `connectivity`, `jobscheduler`, `location`, `deviceidle` et
   les fournisseurs de l'application, `getPermissionInfo`, `legacy_permission`,
   `crossprofileapps`, `uimode`, `netstats` et l'exécution des tâches sont faits, e2e
   `host-services`, `host-netstats`, `process-jobs`) : la connexion,
   qui demande une `WebView` ; ensuite les GApps dans les limites du §2.1. Pour relancer microG :
   `exec --bootclasspath <libcore17> --system-image <system.img> --trace-services
   --input "after-frames 1; settle 3000; tap 350 880; settle 3000; quit"
   <microg>/com.google.android.gms-*.apk aa.host.ProcessLauncher com.google.android.gms`
   (le toucher ouvre « Google Accounts » ; l'affichage de GmsCore demande `Path.nTransform`).
5. **G5 : GApps**. Fait le 14 décembre : le vrai GmsCore de Google (`PrebuiltGmsCore.apk`,
   extrait de l'image GMS par `tools/fetch-android-inputs.sh --gms`) affiche « Google services »
   sur cette image. Entrées de test facultatives `AA_GMS_CORE` (l'APK) et `AA_GMS_SYSTEM_IMAGE`
   (l'image GMS), e2e `process-gmscore-settings`. GmsCore n'a pas d'activité de lanceur :
   `aa.host.ProcessLauncher <paquet> --action com.android.settings.action.EXTRA_SETTINGS`
   l'ouvre comme l'entrée « Google » des Réglages. Pièges levés : la recherche d'un module APEX
   décompressait chaque `.capex` (index par manifeste, `ApexMount::index`) ; une `.so` absente
   (`VfsError`, qui ne dérive pas de `std::exception`) terminait le processus ; les
   `<uses-library>` (`SharedLibraries`, lues dans `/system/etc/permissions` comme `SystemConfig`).
   Manques suivants vus dans sa trace : `SQLiteRawStatement` (API SQLite d'Android 15),
   `AndroidKeyStore`, `getrlimit` et d'autres symboles de ses `.so`, `getInstalledApplications`,
   `getPackageInstaller`, le fournisseur `auth.accounts`, l'enregistrement auprès de Phenotype
   (« snapshot token »). Superpositions RRO de l'image non appliquées (`createIdmap` vide).
   Ensuite (même jour) : « Sign in » (toucher 910,600 après 40 s) mène au parcours d'ajout de
   compte (e2e `process-gmscore-add-account`). Avec le réseau et `AA_WEBVIEW2_LOADER`, le
   checkin forcé réussit en ≈ 11 s mais GmsCore ne l'attend que 10 s (`CheckinHelper`) :
   « Something went wrong », puis `key back` et un second « Sign in » ouvrent la page de
   connexion Google (`MinuteMaidActivity`). Pièges levés : le marqueur « appel de system_server »
   d'`AccountService` suit la transaction sur le fil `binder:` (`ProcessBinder`) ; un paquet
   système hébergé (SetupWizard) a son propre Looper principal sur son fil `<paquet>:main`
   (intrinsèque `Looper.getMainLooper`, Primes vérifie le fil principal) ; un fournisseur d'un
   autre processus de l'application n'est pas installé avant que l'`Application` existe
   (`GmsApplication.attachBaseContext`). Le 14 décembre toujours, l'utilisateur s'est connecté
   à son compte Google dans GmsCore (vérifié à la main : `addAccountExplicitly`,
   `LOGIN_ACCOUNTS_CHANGED`, données hors du dépôt dans `C:\aosp\runs\gms-login`). Pièges
   levés ensuite : un service d'un paquet système (Google Photos, que GmsCore démarre) faisait
   tourner son `Application` sans dossier de données ni uid (`ActiveServices` prépare son paquet
   comme pour une activité) ; cette `Application` plaçait son fournisseur de sécurité en tête et
   changeait les défauts SSL **du processus entier**, et toutes les connexions HTTPS de GmsCore
   échouaient (« Unable to find a default SSL provider ») : les réglages globaux de sécurité
   (`Security.insertProviderAt`, `removeProvider`, `setProperty`, `SSLContext.setDefault`,
   `HttpsURLConnection.setDefault*`) sont ignorés quand le code appelant est celui d'un autre
   paquet (intrinsèques, `Runtime::invoke_bytecode` garde le comportement d'origine pour
   l'application). Aussi : verrous `fcntl` (LevelDB), `F_DUPFD_CLOEXEC`
   (`ParcelFileDescriptor.dup`), `/data/misc_ce` et `/data/misc_de`, uid et données de GSF
   (même `sharedUserId` que GmsCore), propriétés système et `ATrace` pour les `.so`, alarmes
   avec `WorkSource`, écouteur d'état thermique, et une vingtaine de méthodes de services.
   Le Keystore Android est fait le même jour : `KeystoreService` est keystore2
   (`android.system.keystore2.IKeystoreService/default`) avec un KeyMint logiciel sur conscrypt
   (AES GCM/CBC/CTR/ECB, HMAC, ECDSA, ECDH, RSA PKCS#1/PSS/OAEP/brut, certificat X.509 fait
   par le service, clés dans `/data/misc/keystore/aa-keystore.bin` du sandbox), et
   `SystemServer.start` installe `AndroidKeyStoreProvider` comme `ZygoteInit` ; e2e
   `host-keystore` (`KeystoreProbe`). Chaque clé se dit `SecurityLevel.SOFTWARE` ; pas
   d'attestation (`ATTESTATION_KEYS_NOT_PROVISIONED`), pas de StrongBox, pas de clé liée à
   l'authentification (`gatekeeper` : aucun identifiant enrôlé). Un probe d'hôte n'a pas
   d'`Application` : `setUserAuthenticationRequired` y échoue dans `addSids`, pas dans une
   application. GmsCore connecté génère et utilise sa clé sans erreur. Le service
   `app_search` suit (`AppSearchService`, e2e `host-appsearch` par les requêtes AIDL du
   framework, `AppSearchProbe` : un probe d'hôte n'a pas de `Context` pour `AppSearchManager`) :
   une base par paquet et nom, schémas, documents gardés sous leur forme `Parcel` dans
   `/data/system_ce/0/appsearch`, recherche réduite aux mots (tous requis, préfixe ou exact),
   filtres et classements de `SearchSpec`, pages ; pas d'opérateurs du langage de requête, de
   projections, de jointures, de visibilité entre paquets, d'observateurs appelés ni de blobs.
   GmsCore y pose son schéma et ses documents sans erreur. Le service `netpolicy`
   (`NetworkPolicyService`, NetworkPolicyManagerService réduit) garde l'économiseur de données
   (désactivé au départ) et les règles des uid d'application ; permissions d'Android 17 lues
   dans le `Stub` (`MANAGE_NETWORK_POLICY`, `OBSERVE_NETWORK_POLICY`, `ACCESS_NETWORK_STATE`,
   messages « Access denied, requires: » et « NetworkPolicy: Neither user … ») ;
   `ConnectivityManager.getRestrictBackgroundStatus` passe par lui. `IWindowManager.getPossibleDisplayInfo`
   rend l'écran actuel (un seul état d'appareil). e2e `host-platform` (lignes « économiseur de
   données » et « métriques de fenêtre possibles ») ; depuis Settings, e2e
   `process-settings-data-saver` (l'interrupteur appelle `setRestrictBackground`). `PackageService`
   rend aussi `getInstalledModules`/`getModuleInfo` (port de `ModuleInfoProvider` sur les
   métadonnées de `com.android.modulemetadata` ; le nom d'APEX d'un module reste inconnu, null).
   Pas faits : politiques à seuils, forfaits, rappels des écouteurs, état de premier plan d'un
   uid, persistance. **Cronet natif** (18 décembre) :
   le GmsCore de Google charge le Cronet de son module Chimera `CronetDynamite` (libcronet de
   Chromium 149, `…/app_chimera/m/00000001/CronetDynamite.apk!/lib/x86_64/…`) au lieu de se
   rabattre sur Cronet en Java ; e2e `process-gmscore-cronet` (`CronetProbe` : moteur de
   `BaseApplicationContext.getRealCronetEngine`, `CronetUrlRequestContext`, requête vers un serveur
   de la boucle locale, 200 et corps lus). Il a fallu : `eventfd`, `epoll` et `timerfd` dans
   `runtime/bionic/net.cpp` (un compteur derrière une paire de boucle locale qui garde un octet
   tant qu'il est non nul, pour que `WSAPoll` les voie lisibles ; `epoll_wait` en tranches de
   100 ms, EPOLLET pris en niveau), `ALooper` de libandroid dans `runtime/bionic/looper.cpp` (un
   fil de surveillance en `WSAPoll` ; le rappel s'exécute sur le fil du Looper Java depuis
   `nativePollOnce`, sans GIL, par `Process::post_to_looper` → `post_queue_callback` +
   `run_blocking` + `elf::attach_thread`), les bibliothèques **dans un APK** (`apk!/lib/…`, entrée
   stockée alignée sur 4096, comme `open_library_in_zipfile` de bionic), et `nativeLoad` d'un nom nu
   pour un chargeur d'application qui échoue hors de `public.libraries.txt` (avant : succès sans
   effet, d'où l'`UnsatisfiedLinkError` trompeuse sur `internal.J.N`). Aussi : `sigaction`
   (gardé, jamais délivré), conditions sur `CLOCK_MONOTONIC`, `fnmatch`, `_ctype_` (pointeur, pas
   tableau), `mkstemp`, `statfs`, `uname`, `getifaddrs` (liste de la libcore), `__cmsg_nxthdr`,
   caractères larges sur `FILE`, et les fonctions d'API 28-29 que Chromium appelle derrière
   `__builtin_available` (fdsan, `android_res_nquery` en -ENOSYS, `pthread_mutexattr_setprotocol`) :
   un import faible laissé à zéro y planterait. Test unitaire `bionic_events_timers_cronet_imports`,
   e2e `native-load-cronet` (Cronet 102 de microG, qui ne livre pas l'API Cronet : seuls ses
   clients l'apportent). Sur le vrai réseau (`AA_NETWORK_TESTS=ON`, e2e `net-gmscore-cronet-quic`,
   `CronetRemoteProbe` avec le NetLog de Cronet) : HTTPS puis HTTP/3 sur QUIC vers
   `www.google.com` ; QUIC demandait `IP_MTU_DISCOVER` (traduit : Linux DONT 0, WANT 1, DO 2,
   PROBE 3 → Windows DONT 2, NOT_SET 0, DO 1, PROBE 3) et `IP_RECVTOS` ; `recvmsg` ne rend pas
   encore la donnée annexe `IP_TOS` (Chromium s'en passe : pas d'ECN). Pièges : un fil Java dans du
   code natif qui touche le VFS pendant l'arrêt recevait `ThreadKill` à travers les cadres de
   Chromium (le verrou des shims l'avale, l'appel échoue en EIO) ; à la fin d'`exec`, après les
   rapports, `end_process` appelle `ExitProcess` (comme `exit_group`) : les fils natifs encore
   vivants ne voient ni la destruction du runtime ni celle des objets statiques. Suite : signaux délivrés,
   AF_UNIX natif, puis Mapbox/CameraX (`libandroid`, `libjnigraphics`, EGL/GLES).
   **Cloud Messaging** (18 décembre) : `GcmProbe` (sonde asynchrone : `run` rend `false`, le Looper
   principal reste libre, `ProcessLauncher.endFromProbe`) demande le checkin
   (`android.server.checkin.CHECKIN_NOW`), attend l'`android_id` dans les Gservices de GSF, puis lit
   l'écran « FCM Diagnostics » : « Server: Connected », `mtalk.google.com:5228`. Les causes trouvées,
   dans l'ordre : aucune diffusion de démarrage (ajoutées après l'attache du processus, comme
   `UserController`) ; `<allow-implicit-broadcast>` de `SystemConfig` ignorés (GMS :
   `CHECKIN_COMPLETE`, `GSERVICES_CHANGED`, `c2dm.intent.RECEIVE`) ; une **course** dans
   `ensureCertificates` (un appelant recevait un `PackageInfo` sans signatures pendant la vérification
   de l'APK : `GoogleCertificatesRslt: not allowed`) ; GmsCore doit être une mise à jour de son paquet
   système (`FLAG_SYSTEM | FLAG_UPDATED_SYSTEM_APP`, privilégié) ; des services d'Android 17 absents
   faisaient planter GmsCore, dont le gestionnaire d'exceptions tue le processus (sortie 137) : les
   trouver avec `Thread.dumpStack` dans `Process.sendSignal` ; enfin `bindSocketToNetworkHandle`, sans
   lequel GCM résolvait `mtalk.google.com` sans jamais se connecter. Outils : `AA_SETPROP="k=v;…"`
   (comme `adb shell setprop`, par exemple `log.tag.GCM=VERBOSE`) et `Log.isLoggable` qui lit
   `log.tag.<TAG>` comme liblog. Le plantage du module People (« G3AttributionInfo … does not
   match the generated schema », `gjri.d`) venait de `AppSearchService.getSchema`, qui ne rendait
   pas la visibilité des types : `fbrw.a` (« CpgSchemaBuilder ») pose son schéma avec ses types
   imbriqués cachés au système, le relit, et sans type caché réécrit une seconde fois sa requête
   déjà réécrite. La visibilité est gardée et rendue comme le `VisibilityStore` (e2e
   `process-gmscore-people-schema`, `CpgSchemaProbe` appelle le vrai code de GmsCore). Reste : un
   message reçu (expéditeur Firebase).
   **Play Store** (18 décembre) : `Phonesky.apk` (extrait à côté de GmsCore) se lance par
   `aa.host.ProcessLauncher com.android.vending` sur l'image GMS. Faits : service `restrictions`
   (`RestrictionsService`, sans administrateur d'appareil ; `getSystemService` rendait `null` et
   le graphe Dagger de `ClassicApplication` échouait) et `HardwareRendererObserver` (observateur
   de métriques d'images, jamais servi en rendu logiciel : `nGetNextBuffer` rend -1). e2e
   `process-playstore-launch` jusqu'à `AssetBrowserActivity.onResume`. **Blocage** : les
   composants d'un autre `android:process` tournent ici dans le processus principal, avec son
   `Application` ; Finsky choisit son graphe d'injection selon le processus, et
   `PhenotypeUpdateService` (`:instant_app_installer`) échoue (`Cannot cast ptd to adil`). Essai
   manuel (non commité) : sans démarrer les services des autres processus, l'écran « Sign in »
   s'affiche. Il faut de vrais processus séparés par `android:process`.
   **Processus multiples** ([ADR-011](adr/ADR-011-processus-multiples.md), 18 décembre) : P1 et
   P2 faits (`process_ipc.cpp`, `Processes`, `ChildProcess`, `BinderPool`, e2e `host-processes`
   avec `ProcessesProbe`). Un enfant est `anyandroid exec … --process <nom> --binder-pipe <canal>
   <apk> aa.host.ChildProcess [classe]` (mêmes options que le parent, même bac à sable) ; il ne
   démarre pas `SystemServer` : `BinderInternal.getContextObject` y est le `servicemanager` du
   parent (nœud 0). Pièges levés : sur un canal ouvert en synchrone, Windows sérialise lecture et
   écriture (le fil lecteur bloquait chaque envoi) : E/S recouvrantes des deux côtés ; un appel
   synchrone peut doubler des `oneway` encore en file (comme sur Android : seul l'ordre des
   `oneway` vers un même nœud est garanti). L'uid envoyé par le premier processus est 1000 quand
   du code d'hôte (ses services système) est le premier sur la pile. Suite : P3, dont
   `bindApplication` porte un `ParcelFileDescriptor` (mémoire partagée de
   `ApplicationSharedMemory`) : les descripteurs dans les `Parcel` (prévus en P4) viennent avec.
   P3 (19 décembre, option `exec --processes`, désactivée par défaut) : `ProcessList`
   (démarrage à la demande, attache, mort), `attachApplication` reconnaît un enfant par
   `Binder.getCallingPid` et le lie (`ProcessLauncher.bindApplication`), `ActiveServices` passe
   par le fil du processus du service (`pendingStarts` jusqu'à sa création), `remoteProvider`
   attend la publication d'un fournisseur d'un autre processus. Descripteurs dans les `Parcel`
   (`BINDER_TYPE_FD`, dupliqués, fermés avec le parcel) ; entre processus, une région
   d'`ApplicationSharedMemory` (mapping `Local\anyandroid-asm-*`, indexée par description de
   fichier ouvert : un `dup` désigne la même région). Pièges levés : l'application du premier
   processus fermait le descripteur de `system_server` (on lui donne un double, comme Binder) et
   remplaçait son instance (`systemSharedMemoryFd` gardé) ; `isDirectlyHandlingTransaction` doit
   être vrai sur un fil binder (`AttributionSource`) ; les clés de signature faites avec le
   Conscrypt de GmsCore, en tête des fournisseurs du premier processus, ne se lisent pas dans un
   enfant : `PackageService` les refait avec `AndroidOpenSSL` ; `JobSchedulerService` passe par
   `IJobService.Stub.asInterface`. P4 (19 décembre) : `BroadcastQueue` garde le processus de
   chaque récepteur enregistré (`ReceiverList.app`, son `IApplicationThread`) et du récepteur du
   résultat (`resultToApp`), livre un récepteur déclaré dans son `android:process` (démarré
   d'abord), oublie ceux d'un processus mort ; `CursorWindow.nativeWriteToParcel` et
   `nativeCreateFromParcel` (format d'AOSP, fenêtre reçue en lecture seule ; faute d'ashmem
   général, une fenêtre gonflée voyage compactée aussi) ; un fichier ordinaire voyage par chemin,
   drapeaux et position (`process_ipc.cpp`, `file:` à côté de `asm:`) ; service `webviewupdate`
   (enregistré seulement avec la fonctionnalité WebView, donc avec `AA_WEBVIEW2_LOADER`) ;
   `ChildProcess` installe `AndroidKeyStoreProvider` (zygote) ; `calling_uid` rend l'expéditeur
   d'une transaction d'un autre processus hors frontière d'un service de l'hôte (GmsCore relaie
   son authentificateur par ses propres binders : sans cela, `ACCOUNT_MANAGER` refusé) et chaque
   transaction reçue repart de l'identité de son expéditeur (`begin_transaction_identity` :
   `restoreCallingIdentity` laisse une identité dans l'état du fil, héritée sinon par la
   transaction suivante du même fil du pool, d'où un refus une fois sur deux) ; `futex`
   `FUTEX_WAIT_BITSET`/`FUTEX_WAKE_BITSET` (abseil de GmsCore). Preuves :
   `process-bind`, `process-bind-webview`, `process-gmscore-add-account-processes`. Fin de P4
   (19 décembre) : tubes et sockets dans les `Parcel` (`net_socket_export`/`net_socket_import`
   de `libcore_net.cpp` : `WSADuplicateSocketW` pour le pid destinataire final, passé à
   `wire_fd`) ; verrous SQLite et mémoire WAL entre processus (`framework_sqlite_vfs.cpp` :
   table `Local\anyandroid-sqlite-<hachage du bac à sable et du chemin>-locks`, une entrée par
   connexion, règles d'`os_unix.c` recalculées sur toutes les entrées, entrées d'un processus
   mort libérées avant un `SQLITE_BUSY`, régions `-shm` en mappings nommés) ; délai de livraison
   des diffusions (`BroadcastQueue` : 10 s au premier plan, 60 s sinon, fois
   `HW_TIMEOUT_MULTIPLIER`, ANR journalisé sans tuer, processus non démarré sauté,
   `finishReceiver` d'un autre processus ignoré). Preuves : `host-processes` (SQLite),
   `process-bind` (tube, prise, diffusion lente). Écarts : pas d'ashmem général
   (`android.os.SharedMemory` absent : une grande `CursorWindow` voyage copiée), état AF_UNIX
   et `SCM_RIGHTS` non transportés. Puis (19 décembre) **processus séparés par défaut** :
   `exec --single-process` pour l'ancien mode (`--processes` reste accepté), e2e
   `process-gmscore-add-account-single-process` pour le couvrir. Ce que cela a révélé : le
   service `permission_checker` manquait (`PermissionCheckerService`, fournisseur d'un autre uid
   comme `gservices` de GSF servi par un enfant) ; les enfants démarrent en
   `BELOW_NORMAL_PRIORITY_CLASS` (groupe d'arrière-plan d'`OomAdjuster`), sans quoi le premier
   processus ratait le délai de 4 s de la poignée de main QUIC ; `PROCESSORS` dans
   `tests/CMakeLists.txt` (4 pour un test de GmsCore) : sans lui `ctest -j6` lançait plusieurs
   GmsCore à quatre processus ensemble et sept tests dépassaient leurs délais. Le Play Store
   (`process-playstore-launch`, CODE 0) lance `:instant_app_installer` et `:background` dans
   leurs processus et va jusqu'à `UnauthenticatedMainActivity`. P5 fait le même jour : e2e
   `process-playstore-sign-in`, l'écran « Google Play — Sign in » sondé au pixel (quatre
   processus : principal, `:instant_app_installer`, `:background`, `:quick_launch`). Toucher
   « Sign in » ne fait encore rien : le Play Store attend GmsCore lancé à côté de lui
   (« Phenotype.API is not available ») et son authentificateur `com.google`. Suite : faire
   tourner deux applications ensemble (le Play Store et GmsCore, application système).
   ADR-012 M1 (20 décembre) : `ProcessList` démarre le processus d'un autre paquet
   (`exec image:<chemin> --uid <uid>`, `Processes.start(nom, entrée, apk, uid)`), le lie avec
   l'`ApplicationInfo` de son paquet ; services d'un autre paquet dans ses processus ; ses
   fournisseurs et récepteurs explicites seulement s'il tourne déjà (`runsPackage`), sinon
   hébergés comme avant : nos processus se distinguent par leur nom seul, et Contacts et
   ContactsProvider partagent `android.process.acore` (M1 bis : nom et uid). Fichiers passés par
   poignée Windows dupliquée (`OpenFile::host_handle`) ; `on_exit_request` finit le processus
   (exit_group) et écrit le fil ; processus mort avant de s'attacher relancé ; services relancés
   (`scheduleServiceRestartLocked`) ; `checkUidPermission` d'un uid partagé = union de ses
   paquets ; `canRunHere` exige le même uid. Preuve : `process-playstore-gmscore`. Suite : M2
   (activités d'un enfant, puis `system_server` séparé, qui ôte la limite « une application qui se
   relance termine tout »).
   M2a et M2b (22 décembre) : un enfant envoie au premier processus, par la trame `kSurface`,
   ses couches (plage d'identifiants `((pid % 32000) + 1) << 16`), les opérations de ses
   transactions (`LayerOp`, appliquées par `apply_op`) et ses images (deux mappings nommés
   `Local\anyandroid-surface-<pid>-<couche>-<0|1>`) ; le compositeur du premier processus les
   compose. Les entrées passent par la trame `kInput` : ATTACH quand l'`InputEventReceiver` de
   l'enfant s'attache (le canal lu d'un `Parcel` d'un autre processus garde son `owner`), EVENT
   avec le numéro de séquence du répartiteur, FINISHED en retour, DETACH ; identifiants de
   connexion préfixés du pid. Preuves : `process-bind` (fenêtre de `:remote` sondée),
   `process-bind-touch` (appui reçu par `:remote`, fenêtre repeinte). M2c (22 décembre) :
   `ActivityRecord.thread`, `threadOf(rec)` (l'activité initiale et celles du processus principal :
   `sApplicationThread`), `launchWhenAttached` ; les enfants enregistrent `LifecycleLog` par
   `Looper.setObserver` et publient `ProcessDebug` (`aa.debug:<processus>`) pour les sondes ;
   `InputService` : écouteurs par pid. Preuves : `process-bind-activity`,
   `process-bind-activity-back`, et GmsCore (`.ui`) dans `process-gmscore-settings`,
   `process-gmscore-add-account`, `net-gmscore-fcm`. M2e (22 décembre, option
   `exec --system-server`, `Processes.systemServer()`) : `ProcessLauncher.attachedAsSystemServer`
   lie le premier processus comme `android`/`system` et lance l'activité initiale dans un enfant ;
   `inOwnProcess` (ATS, `ActiveServices`, `BroadcastQueue`) vrai pour tout le paquet ;
   `ActivityTaskService.processDied` relance au lieu de retirer (`reportedResumed`,
   `processDeaths`). Ne pas lire les ressources de l'`Application` du premier processus pour un
   autre paquet : comparer à son `getPackageName()`. M2d (22 décembre) : `inOwnProcess` d'ATS
   vrai pour une activité d'un autre paquet (sauf `android` et le processus `system`),
   `preparePackage` sauté alors ; preuve `process-playstore-add-account`. Suite :
   `--system-server` par défaut (même jour ; `--app-in-system-server` pour l'ancien mode) :
   sondes par `ProcessDebug` (PROBE, DRAWN) et `aa.launcher`, `--wall-clock-offset` vers les
   enfants. Une référence e2e montre désormais « processus attaché : system (system_server
   seul) » puis le processus de l'application « (un autre processus Windows : true) ». M1 bis
   (22 décembre) : clé `ProcessList.key(nom, uid)` partout (`thread(nom, paquet)`,
   `whenAttached`, écouteurs de mort qui reçoivent la clé) ; tous les fournisseurs étrangers
   dans leur processus ; `exec image:/apex/…` et `image cat` lisent un APK de module APEX ;
   attributs étendus du VFS (`Mount::getxattr`…, flux NTFS `aa.xattr.<hex>`). Démarrer
   MediaProvider coûte ≈ 20 s : les tests qui l'utilisent attendent. Suite : M3, récepteurs
   déclarés des autres paquets : faits (`BroadcastQueue.inOwnProcess` vrai pour un autre
   paquet hors plateforme, `PackageService.componentsFor` cherche les récepteurs d'un paquet
   système visé par `setPackage`) ; preuve `process-bind-other-receiver`.

## 10. Savoir-faire technique

- **Classes du cœur et bytecode de libcore** : `Object`, `String`, `Class`, `Thread`,
  `Throwable`… sont celles du registre, complétées à l'exécution par le bytecode de libcore
  (méthodes et champs statiques ; les champs d'instance sont ceux de la disposition native). Une
  méthode du registre marquée `bytecode_with_libcore` cède la place au bytecode d'Android quand un
  chemin d'amorçage est chargé : c'est le cas des constructeurs et accesseurs de `Thread` et de
  `Throwable`, dont l'état est dans les champs de libcore (`name`, `tid`, `nativePeer`…,
  `detailMessage`, `cause`, `backtrace`…). `libcore natives --core` liste les membres du cœur
  qu'aucune des deux sources ne fournit et que du code exécutable atteint : il doit rester à 0.
- **Exceptions du runtime** : `make_throwable` exécute le constructeur de l'exception comme
  `ThrowNewWrappedException` d'ART ; il pose les champs directement pour `StackOverflowError`,
  `OutOfMemoryError` et toute exception levée pendant la construction d'une autre.
- **Arguments des natives** (`NativeArgs`) : en mots de 32 bits. Natives d'instance : l'argument
  0 est `this`. Un `long`/`double` prend **deux** mots : pour `(JFF)V` statique, `i64(0)` puis
  `f32(2)`, `f32(3)` ; pour `(JJI)Z`, `i64(0)`, `i64(2)`, `i32(4)`. Une erreur d'indice ne plante
  pas : elle lit le mot de poids fort d'un `long` (vécu sur `Canvas.nClipPath`). Retours :
  `rt::ret_int/ret_long/ret_float/ret_bool/ret_obj`.
- **Objets natifs** exposés à Java : jamais des pointeurs, toujours une `HandleTable<T>` avec une
  étiquette unique (§8) ; état protégé par un `std::mutex` ; quand une native lit deux objets et
  en écrit un, copie les sources sous leur verrou puis écris (l'objet de sortie peut être une
  source). Libération par `register_free_function` (pour `NativeAllocationRegistry`) ou par la
  native de destruction ; `VirtualRefBasePtr` compte les références des arbres `VectorDrawable`.
- **Fidélité** : une native graphique reproduit l'algorithme de HWUI/Skia (constantes, ordre des
  opérations flottantes, messages d'erreur mot pour mot) et son test unitaire le vérifie sur des
  valeurs calculées à la main. Les parties sans pixels restent explicites (« attend le moteur de
  rendu (J7) »).
- **Code d'hôte Java** : chaque service étend le vrai `IXxx.Stub` (constructeur
  `Stub(PermissionEnforcer)` avec `LocalPermissionEnforcer.INSTANCE` : `Stub()` exige un contexte
  système), est enregistré dans `SystemServer.start`, et ses déclarations dans `stubs/` doivent
  correspondre à `framework.jar` (vérifie avec `jarapi.py` ; `ServicesProbe.checkOverrides`
  signale les orphelines). Une méthode d'interface non implémentée apparaît « (non implémentée) »
  dans la trace et renvoie une valeur neutre.
- **Symboles du NDK qui dépendent du framework** : ils passent par `bridge::platform_symbol` (`native_symbols.h` ;
  `native_fonts.cpp`, `native_families.cpp`, `native_services.cpp`). `with_native_runtime` prend le verrou global et ne
  laisse sortir aucune exception. Un test qui attache son propre `bionic::Process` met `p.symbols =
  &bridge::platform_symbol`. La table de polices vient de `Typeface.loadNativeSystemFonts()`, appelé à la première lecture.
- **Appeler le code d'une bibliothèque** : `elf::commit_stack` avant d'y entrer sur un nouveau fil. Sans elle, une grande
  trame dépasse la page de garde de Windows et le processus disparaît sans message (0xC0000005 ou rien). Au-delà de huit
  registres, une bibliothèque arm64 reçoit ses arguments du traducteur (`Runtime::set_translated_calls`).
- **Un processus qui meurt** : cherche « Fatal signal » dans sa sortie, puis son code de fin, écrit par le processus parent.
  `lldb` plante sur ce programme et fige la cible : ne t'en sers pas.
- **Lignes de commande** : Windows s'arrête à 32 767 caractères. `build_host_dex.cmake` donne ses classes à D8, et ses
  sources à javac, dans un fichier `@…`.
- **Temps et attentes** : toujours `aa::clock::monotonic_nanos()` / `unix_millis()` ; les
  attentes passent par `Runtime::park` (fin d'attente par pas de 1 ms sur minuteur haute
  résolution). Un test de durée se juge sur un quantile bas (machine chargée), pas sur la
  médiane.
- **VFS** : erreurs en `errno` Linux, jamais de nom de l'hôte dans un message ; wine 9 n'a pas
  `FileDispositionInfoEx`/`FileRenameInfoEx` (le repli est testé sous wine, le chemin POSIX par
  la CI).
- **Code d'AOSP repris tel quel** : Android compile tout avec `-ftrivial-auto-var-init=zero` ; une bibliothèque reprise
  peut compter dessus sans le dire (`bionic-dns`, 28 décembre : une attente de durée quelconque). Une erreur qui ne vient
  que sous charge se mesure d'abord : dix copies du même test pendant une minute, avant et après.
- **Pièges MinGW** : pas d'objet `thread_local` avec destructeur ; ajoute les en-têtes standard
  explicitement ; `-Wshadow`, `-Wsign-compare` sont des erreurs.
- **Journal** : `log::debug/info/warn` (`common/log.h`) ; `--log-level debug` sur la CLI.

## 11. En suspens

- **Outil de progression** (`tools/progress.py`, `docs/progress.*`, badges) : une revue a relevé
  des chiffres codés en dur (libcore, Dalvik, nombre de tests), un badge du pont mal étiqueté,
  des commits du robot à chaque push (horodatage), une lecture fragile de STATUS.md, du SVG non
  échappé, `progress.json` qui duplique la matrice d'API, et un lien de tableau de bord vers un
  autre compte (`boykopovar`). À corriger en une fois, avec des tests.
- **Branches locales** : `dev-fd`, `dev-gl2`, `dev-egl14` et `dev-perf` sont dans `main`.
- **Branches distantes** : nettoyées le 9 décembre ; seule `main` reste (`claude/funny-allen-6r5l5g`
  et `worktree-j4-launch-test` étaient déjà fusionnées ; `worktree-j5-looper-driven`, le pilote de
  Looper à horloge virtuelle abandonné pour `common/clock.h`, a été supprimée).
- **Registre d'« honnêteté » à l'exécution** (idée tirée d'ANDROWIN) : consigner ce qui a été
  réellement simulé pendant une exécution et l'exiger dans un test.
- Le stockage aconfig des APEX (`/metadata/aconfig`) n'est pas servi (message
  `ERROR_PACKAGE_NOT_FOUND: com.android.scheduling.flags`, sans conséquence aujourd'hui).
- Seuls le `ReferenceQueueDaemon` et le `FinalizerDaemon` de la libcore sont lancés (`gc.cpp`,
  `start_daemons`, à la première remise de références) : pas de `FinalizerWatchdogDaemon`, pas
  de tâches du tas. Les `Cleaner` (dont ceux de `NativeAllocationRegistry`) s'exécutent sur le
  premier, les `finalize()` sur le second. L'inscription a lieu dans `Runtime::alloc`
  (`FinalizerReference.add`, comme `mirror::Class::Alloc`) : une native qui alloue un objet
  finalisable exécute donc du Java ; le ramasse-miettes suit l'ordre de
  `ReferenceProcessor` (faibles, puis finalisables marqués, puis fantômes).

## 12. Pour chaque tâche, avant de dire « fait »

1. Le changement suit l'AOSP réel (signature vérifiée, algorithme reproduit) ou est déclaré
   partiel avec une note honnête.
2. Un test unitaire ou e2e le couvre ; toute correction ajoute un test de régression.
3. `ninja -C build` sans avertissement, `ctest` vert (hors échecs attendus et documentés),
   `tools/dev/launch.sh` va au moins aussi loin qu'avant.
4. Relis ton diff en adversaire : indices d'arguments, débordements, verrous, fins de ligne,
   includes.
5. STATUS.md (et l'ADR concerné) mis à jour ; matrice d'API régénérée si besoin.
6. Commit en français sans ligne d'attribution, rebase sur `origin/main`, push sur `main`,
   puis vérification de la CI Windows.

## 13. Leçons des sessions précédentes (à ne pas reproduire)

Le 17 octobre 2026, une session travaillant en parallèle a poussé J8 à J10 et la fin de G2
(`ff677b9` à `2d97a20`) depuis un environnement **sans R8 ni entrées Android**. Ce qui s'est
mal passé, pour que cela ne se reproduise pas (les règles correspondantes sont dans
[CLAUDE.md](../CLAUDE.md)) :

1. **Code Java jamais compilé.** Sans `-DAA_R8_JAR`, le DEX d'hôte n'est pas construit : les
   modifications de `runtime/android-host` (`ActivityTaskService`, `WindowService`, stubs) ne
   compilaient pas, et `main` était cassé pour toute configuration complète (réparé par
   `c1ebbc4`). Une déclaration `ProfilerInfo` implémentait `Parcelable` avec un `CREATOR`
   initialisé, ce que les règles de `stubs/` interdisent.
2. **Signatures d'Android 17 non vérifiées.** `activityStopped` (qui prend un
   `HandoffActivityData` de plus) et `IWindowSession.remove` (qui prend un `IBinder` et non un
   `IWindow`) ne surchargeaient rien : le vrai framework ne les appelait jamais, et la fermeture
   des dialogues comme le retour du focus de J9 ne pouvaient pas marcher. Deux méthodes publiques
   d'un service ne surchargeaient rien non plus. `e2e-host-services` l'affichait (« orphelines »),
   mais il n'avait pas été lancé.
3. **Les e2e n'ont jamais tourné.** Les messages annoncent « 27/27 suites CTest » : c'est la
   configuration de la CI, sans le vrai framework. La suite complète en compte 37.
4. **Des jalons et des pourcentages sans preuve.** G3 est passé de 88 à 94 puis à 100 % en une
   heure, le total de 51 à 65 %, et G2 à 100 %. « J10 : une application AOSP affichée » a été
   déclaré atteint alors qu'aucune application AOSP n'a été lancée : le commit J10 ne contient
   qu'un test unitaire.
5. **Des tests qui simulent au lieu de prouver.**
   `input_interactive_click_and_back_navigation_pipeline` pilote un `TestReceiver` smali : il
   n'y a ni `View.onClick`, ni `Activity`, ni vrai retour arrière. Le clic dans la vraie
   application n'avait jamais été essayé.
6. **CI Windows ignorée.** Elle est rouge depuis le lot G2 (`gc_cleaners_and_reference_queue`
   échoue sous Windows, pas sous wine) et personne ne l'a relue après le push. La cause était une
   aide de test (`scrub_stack`) que GCC supprimait entièrement : avec GCC 15, une copie périmée
   d'une poignée sur la pile retenait l'objet.
7. **Approximations et API d'une autre version d'Android.** Focus et entrées donnés au dernier
   récepteur créé (une fenêtre de toast volerait les clics) au lieu du routage d'InputDispatcher
   par cadre et par drapeaux ; assombrissement `FLAG_DIM_BEHIND` fixé à 60 % au lieu de
   `dimAmount`. Surtout, le pipeline d'entrées appelait `dispatchInputEvent(int, InputEvent)`
   comme méthode d'instance, alors qu'Android 17 la déclare `static (WeakReference, int,
   InputEvent)`, et liait `InputEventReceiver.nativeDispose` en `(J)V` au lieu de `(JZ)V` : aucun
   événement ne pouvait atteindre la vraie application. Son test unitaire passait parce que son
   récepteur smali reproduisait l'ancienne API. Il manquait aussi le service `audio` : le premier
   vrai clic aurait planté l'application (`View.playSoundEffect`).
8. **Commits trop gros et mal formés.** `54d8b88` mélange pile d'activités, fenêtres, focus,
   compositeur, documentation et chiffres d'avancement. Sept messages sont sans accents, l'un
   commence par un BOM (`ff677b9`), et treize des quatorze n'ont pas les lignes d'attribution.
9. **Pas de coordination.** La session a poussé sur la branche d'une autre session et a
   réécrit en parallèle les mêmes sujets (entrées, compositeur), ce qui a obligé à arrêter et
   relancer du travail.
10. **Remplacer la libcore au lieu de l'alimenter.** `9970c81` ajoutait `ReferenceQueue`,
    `PhantomReference` et `sun.misc.Cleaner` aux classes « cœur de VM » réécrites en C++ : la
    vraie libcore était remplacée par une version incomplète (`remove()` qui ne bloque pas, ni
    `add` ni `enqueuePending`), et du code Java tournait à la fin du ramasse-miettes, parfois au
    milieu d'une allocation. La règle du projet est l'inverse : exécuter le code d'AOSP et ne
    fournir que la frontière (ici, ce que fait le GC d'ART : vider les référents et appeler
    `ReferenceQueue.add`).
11. **Des natives liées à des signatures qui n'existent pas.** Les ajouts G2 du 17 octobre
    liaient `Memory.peekInt(J)I`, `Linux.flock`, `clock_gettime`, `ioctlInt(…, MutableInt)` ou
    `duplicateForMapping0`, absentes de la libcore 17 : jamais appelées, elles passaient pour une
    couverture (`libcore natives --orphans` les liste). `dup` rouvrait le fichier par son chemin
    (avec `O_TRUNC` : le fichier était vidé). `MethodHandle` reprenait les genres de poignée et
    les champs (`info`, `nominalType`) d'une ancienne version d'Android : sur Android 17, `IGET`
    vaut 8 et non 9, et rien ne passait par `asType` ni par les transformateurs. Les annotations
    venaient d'une classe synthétique, sans valeurs par défaut. Tous ses tests unitaires
    passaient, sur un mini-framework smali ; la vraie libcore (`aa.host.LibcoreProbe`) échouait
    dès la première ligne.

### Leçons des 22 et 23 décembre

1. **« Vert seul » écrit sans l'avoir vérifié.** Le message de `a37c339` dit que trois tests rouges de la
   campagne étaient verts relancés seuls. Deux seulement l'avaient été ;
   `process-gmscore-add-account-single-process` ne l'avait pas été (il est vert, vérifié ensuite).
2. **Un fichier partagé commité en entier.** `863400c` a emporté dans `CMakeLists.txt` deux sources d'un
   agent, absentes du dépôt : CI rouge à la configuration, réparée par `fb20d4d`.
3. **`git stash` pendant qu'un agent écrit** dans le même arbre : son travail a failli être perdu. D'où un
   `worktree` par agent.
4. **Une construction qui en écrase une autre** par des variables `AA_*` copiées (§3) : deux faux échecs.
5. **Une capacité rendue visible change les applications.** Dès qu'EGL a eu un affichage, GmsCore a lu GL
   par `GLES10`, sans natives : checkin et FCM cassés. Après avoir activé une capacité, relance la
   campagne complète, et n'annonce que ce qui est réellement lié (défaut 1 du §8.5).
6. **Windows Server n'est pas un Windows de bureau** : son décodeur WebP est listé mais ne démarre pas.
   Vérifie qu'un composant fonctionne, pas qu'il existe.
7. **Une vérification qui ne voit pas tout rassure à tort.** `check_handle_kinds` ignorait 41 tables sur 75,
   dont deux doublons réels.

### Leçons du 25 décembre

1. **La leçon 5 encore.** Le commit « plantage d'une application » fait appeler `RuntimeInit.commonInit`, qui attache l'étiqueteur de sockets
   d'Android : `TrafficStats` n'avait pas ses natives, et GmsCore plantait en boucle. Le commit était fait quand
   `process-gmscore-settings` l'a montré (réparé par « étiquettes de trafic des sockets », avant tout push). Un changement du démarrage des
   processus se commite après les tests de GmsCore et du Play Store.
2. **CMake par le chemin sans accent.** `cmake build-aa` depuis la jonction retient le vrai chemin (`C:\Users\Léo\…`)
   et javac ne trouve plus les sources (« package android.app.appsearch.aidl does not exist »). Toujours
   `cmake -S C:/AnyAndroid -B C:/AnyAndroid/build-aa`.
3. **Une ligne de journal, une écriture.** Les processus de l'appareil se partagent stdout et stderr. `std::fprintf(stderr)`
   de MinGW fait une écriture par octet et `std::fwrite` deux pour une longueur impaire : des lignes se mélangeaient sous
   charge, et un test échouait. Dans `runtime/` et `apps/`, seulement `aa::log::write_standard` et `print_error` (test
   `standard-output`). La première mesure n'avait essayé que des longueurs paires et avait conclu trop vite.
4. **Un plantage que le test ne regarde pas reste.** Le Play Store plantait en arrière-plan dans un e2e vert (type de service
   `systemExempted`) ; `process-gmscore-settings` échoue maintenant si une application plante (option REJECT).
