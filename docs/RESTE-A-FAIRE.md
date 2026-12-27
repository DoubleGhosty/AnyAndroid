# Ce qui reste à faire vers « Android natif sur Windows »

*Analyse du 22 décembre 2026, sur `main` au commit `8ef2f32`, complétée le 23. L'état à jour, ce qui n'est
pas testé et l'ordre du travail sont dans [HANDOFF.md](HANDOFF.md) §8 et §9.* Sources : [README.md](../README.md),
[STATUS.md](STATUS.md), [HANDOFF.md](HANDOFF.md) §9 et §11, les ADR, `tests/CMakeLists.txt` et
les marques « Not done », « non implémenté » et `throw_unsupported` du code. Ce document ne
compte aucun jalon : il liste ce qui manque. Les preuves restent dans STATUS.md.

Effort : **S** = un jour ou moins, **M** = quelques jours, **L** = une à trois semaines,
**XL** = plus d'un mois. « Utilisateur » : le travail demande un compte, un téléchargement
qu'il doit accepter, ou une décision qui lui revient.

## 1. Résumé

| Étape | Avancement (STATUS) | Ce qui la termine |
|---|---:|---|
| G0 Mesure | 100 % | fait |
| G1 Runtime | 100 % | fait |
| G2 libcore AOSP | 100 % | fait (0 native manquante) |
| G3 framework.jar, application AOSP | 100 % | fait (DeskClock, Calendar, Settings…) |
| G4 Couche native ELF | 94 % | `libandroid`, le reste de `libjnigraphics`, un vrai `dlclose`, un espace de noms par chargeur de classes |
| G5 microG puis GApps | 52 % | critère de l'ADR-002 : « GSF + GmsCore démarrent, connexion d'un compte de test, **notification FCM reçue** » ; puis le Play Store qui installe |
| **Total pondéré** | **≈ 88 %** | |

Le but (README, STATUS) : un APK s'ouvre comme un programme Windows ordinaire, dans sa fenêtre,
sans machine virtuelle ni émulateur, Google Play Services compris. Les pourcentages mesurent le
plan des ADR. **Ils ne couvrent pas** plusieurs sujets sans lesquels un utilisateur ordinaire ne
pourra pas s'en servir : OpenGL ES, codecs média, performance, installateur, lanceur,
notifications Windows, isolation. Ces sujets sont regroupés en §2.3. Une fois G4 et G5 à 100 %,
le projet restera un prototype de recherche tant qu'ils ne sont pas traités.

## 2. Par étape

### 2.1 G4 : code natif (93 %)

**ABI ARM64 incomplète** (STATUS G4 « Pas encore », ADR-013 « Écarts connus »).
- *Manque* : les structures de plus de 16 octets passées ou rendues par valeur (AAPCS64 : par
  adresse et X8 ; System V : autrement), les HFA, plus de huit arguments flottants (sauf `printf`, `scanf` et
  les `Call…Method` de JNI, faits), `fenv`/FPCR, `mallinfo`, les `syscall` bruts (`SVC #0`)
  autres que `futex`, `gettid` et `getrandom`, le masque de signaux de `sigsetjmp`.
- *Pourquoi* : chaque écart fait planter ou rend un résultat faux dans une bibliothèque ARM
  seulement. Ces bibliothèques font la majorité du Play Store et des jeux.
- *Comment* : `runtime/arm64/host_call.S`, `guest_abi.cpp`. Pour les structures, il faut la
  signature : la prendre aux imports connus (table des shims) ou au `jmethodID`, comme pour
  `Call*MethodV`. Prouver par des tests unitaires du type `arm64_calls_the_host`.
- *Effort* : M. *Utilisateur* : non.

**Fautes et signaux de l'invité.**
- *Fait* : fautes des bibliothèques x86_64 (22 décembre), minuteries dans les deux architectures (26), fautes de
  l'invité ARM64 et `sigaltstack` pour lui (27).
- *Manque* : une faute dans une fonction de l'hôte appelée par une bibliothèque (`memcpy(NULL, …)`, `strlen` d'un
  pointeur faux) termine le processus au lieu d'être un signal, dans les deux architectures. `sigaltstack` en x86_64 :
  un débordement de pile y reste fatal. Pas d'exception C++ qui traverse des cadres de l'hôte. Aucun signal ne vient
  d'un autre processus (ADR-009, « Écarts restants »).
- *Pourquoi* : Breakpad/Crashpad (rapports de plantage) et les machines virtuelles embarquées (JavaScriptCore,
  Hermes, mono) se servent de `SIGSEGV`.
- *Comment* : dans le gestionnaire vectorisé (VEH) de `runtime/bionic/signals.cpp`, remonter de la fonction de l'hôte
  à son appelant pour les fonctions sans verrou (`mem*`, `str*`). Entre processus : une trame sur le canal de
  `process_ipc.cpp`.
- *Effort* : M. *Utilisateur* : non.

**Mémoire partagée.**
- *Fait le 23 décembre* : ashmem, `memfd_create`, `android.os.SharedMemory` et les blobs de
  `Parcel` (plus de 16 Kio : région partagée passée par descripteur, e2e `host-processes`).
- *Manque* : `AHardwareBuffer`. Une projection `mmap`
  partagée ne voit pas les écritures faites ensuite par un descripteur (ADR-009). Une
  `CursorWindow` de plus de 16 Kio voyage copiée.
- *Pourquoi* : les grands `Bitmap` passés par Binder (notifications, partage), les gros curseurs,
  les codecs et Chromium en dépendent.
- *Comment* : un mapping Windows nommé derrière un descripteur du VFS. Le mécanisme existe déjà
  pour `ApplicationSharedMemory` et les régions `-shm` de SQLite. Le passage par poignée dupliquée
  existe aussi (`OpenFile::host_handle`).
- *Effort* : L. *Utilisateur* : non.

**AF_UNIX et descripteurs.**
- *Manque* : `SCM_CREDENTIALS` natif, l'état AF_UNIX (nom, `SCM_RIGHTS` en attente) qui passe
  d'un processus à l'autre, AF_NETLINK (EAFNOSUPPORT). `MessageQueue.nativeSetFileDescriptorEvents`
  est fait depuis le 23 décembre (sockets et tubes regardés toutes les 10 ms, e2e `host-fd-events`).
- *Effort* : M. *Utilisateur* : non.

**Bibliothèques NDK de la plateforme.**
- *Mesure* : `tools/dev/ndk_coverage.py` compare les symboles des vraies bibliothèques de l'image aux
  nôtres (une bibliothèque dont un symbole manque ne se charge pas). Le 27 décembre : `libm` 286/286,
  `libaaudio` 89/89, `libOpenSLES` 56/56, `libc` 1454/1454, `libz` 97/99, `liblog` 19/56, `libdl` 12/12,
  `libjnigraphics` 3/39, `libandroid` 215/459, `libmediandk` 237/379, GLES 2/3 409/846 ; rien pour `libvulkan`, `libbinder_ndk`,
  `libcamera2ndk`, `libamidi` et `libsync`. L'image exporte aussi des symboles que le NDK n'offre pas aux
  applications (marqués `systemapi` ou `llndk` dans les fichiers `.map.txt` d'AOSP) : les deux qui manquent à `libz`
  et les 37 qui manquent à `liblog`.
- *Manque à `libc`* : aucun symbole, mais `fork`, `popen` et `system` échouent (pas de shell, pas de copie d'un
  processus), et `exec` ne marche que dans un programme lancé seul. Des fichiers : dates d'accès et
  fractions de seconde, droit d'exécution, vrais verrous `fcntl` et `FileChannel.lock`.
- *Manque au son natif* : enregistrement (`AudioRecord`, permission `RECORD_AUDIO`), sources URI, descripteur et
  `AndroidBufferQueue` d'OpenSL ES, effets, `AcquireJavaProxy`, vitesse sans changement de hauteur, liste des
  périphériques (`getDeviceIds`), rappels de déconnexion et de routage, essai d'un jeu réel sous Oboe ou FMOD.
- *Manque* : `libjnigraphics` ne gère que les `Bitmap` ARGB_8888. `libandroid` a
  `ALooper`, `ANativeWindow`, `ANativeActivity`, `AInputQueue`, `AAssetManager`, `AConfiguration`,
  `AChoreographer` et `ASensorManager` (sans capteur) depuis le 24 décembre ; il lui manque
  `AHardwareBuffer`, `ASurfaceControl`, `AFont`, `APerformanceHint`… `libmediandk` a
  `AMediaFormat`, `AMediaCodec` et `AMediaExtractor` depuis le même jour, et la sortie vers une `Surface` depuis le
  25 décembre ; il lui manque les encodeurs, `AMediaMuxer`, `AMediaCrypto`, `AMediaDrm` et `AImageReader`. Relevé du
  24 décembre : CameraX, Mapbox, OpenCV et WebRTC se chargent ; il manque `libdataloader.so` à une
  bibliothèque du Play Store.
- *Comment* : `runtime/bionic/jnigraphics.cpp` et `looper.cpp` servent de modèles ;
  `anyandroid native load <apk|.so>` donne la liste exacte des symboles manquants.
- *Effort* : M pour `libandroid`. Le reste de `libmediandk` dépend des codecs (§2.3). *Utilisateur* : non.

**Chargeur ELF.** `dlclose` ne décharge rien. Il n'y a qu'un espace de noms par processus (un par chargeur de
classes sur Android), et les `DT_NEEDED` ne sont pas cherchés dans `/system`. Une méthode native qui reçoit plus de
16 arguments sur la pile n'est pas prise en charge (`jni.cpp`). *Effort* : M. *Utilisateur* : non.

**`libquadmath`.** Les `long double` de `libm`, de `printf` et de `strtold` passent par la bibliothèque de GCC, sous LGPL
(version 2 ou suivante) et liée statiquement (`math_long.cpp`, `format.cpp`, `locale.cpp` et `scan.cpp` de
`runtime/bionic`, `runtime/arm64/guest_abi.cpp`). Une distribution commerciale fermée devrait alors fournir de quoi relier
le programme. *Comment* : reprendre les fonctions ld128 de bionic (FreeBSD, licence BSD), ou lier la bibliothèque en DLL.
*Effort* : M. *Utilisateur* : décision de licence.

**ARM 32 bits** (armeabi-v7a), non pris en charge. Cela touche les anciens jeux et les
applications qui ne livrent que du 32 bits. dynarmic a une interface A32, mais il faudrait un
second ABI bionic et une autre taille de pointeur. *Effort* : XL. *Utilisateur* : décision de
périmètre.

**Validation sur d'autres applications ARM seulement.** MuPDF est la seule
(`process-mupdf-arm64`). D'autres applications F-Droid, prises avec leur SHA-256 comme
`fetch-android-inputs.sh --mupdf`, révéleraient les écarts suivants. *Effort* : M.
*Utilisateur* : non pour F-Droid.

**Performance de la traduction** : de l'ordre de ×2 à ×5 (ADR-013). Rien n'a été mesuré ni
optimisé. *Effort* : L.

### 2.2 G5 : services Google (52 %)

**Le Play Store installe des applications.**
- *État* : connecté à un compte le 22 décembre, à la main (M3 de l'ADR-012). Le 27 décembre, avec le
  propriétaire et à la main, Gemini et Google Tasks installés depuis le Play Store ; Tasks s'affiche,
  Gemini charge son contenu, mais pas à chaque lancement (sujet suivant). Aucun e2e ne refait ce parcours.
- *Fait le 22 décembre* : les sessions et l'installation d'un APK local (e2e `process-install`). Le texte
  qui suit est l'analyse d'origine.
- *Manquait* : `PackageInstallerService` ne faisait pas les sessions (« Not done: sessions
  (createSession, openSession, commit), uninstall, archiving »). Une installation à l'exécution
  demande aussi : l'ajout du paquet à `PackageService` (aujourd'hui, l'index vient de l'image et
  des APK passés à `exec`), le stockage persistant sous `/data/app`, les diffusions
  `PACKAGE_ADDED`, puis le lancement de l'application installée.
- *Pourquoi* : c'est l'usage attendu de « Google Play compris ».
- *Comment* : porter `PackageInstallerSession` et la partie installation de
  `PackageManagerService` (Android 17), d'abord prouvés par un e2e sans réseau : une application
  d'exemple installe un APK local par session. Ensuite seulement le Play Store.
- *Effort* : L, puis M pour le parcours du Play Store. *Utilisateur* : non pour les sessions ;
  oui pour l'essai du Play Store (compte, réseau).

**Gemini ne se connecte pas à chaque lancement.** Cause probable trouvée le 27 décembre, ni reproduite ni
corrigée.
- *Vu* : même version, même profil ; un lancement où toutes les requêtes expirent, les suivants normaux.
  Dans le lancement raté, la vérification d'éligibilité du compte ne se termine jamais. Elle attend, avant la
  première ligne qui manque au journal, trois questions posées ensemble et sans délai :
  `AccountManager.getAccountsByTypeAndFeatures` (`service_uca`, `service_usm`, `service_hgp`).
- *Hypothèse* : chaque question lie le service d'authentification de GmsCore
  (`AccountService.FeatureSession`), et `ActiveServices` relâche son verrou entre les étapes, là où AOSP garde celui d'AMS du début à la fin :
  `bringUp` note le service créé avant d'envoyer `scheduleCreateService` (la préparation du paquet est entre
  les deux), donc un autre fil peut envoyer `scheduleBindService` avant, et ActivityThread ignore ce
  message ; `bindService` peut aussi s'attacher à un service qu'`unbindService` est en train d'arrêter. Dans
  les deux cas `connected` n'arrive jamais, et la question reste sans réponse.
- *Vu aussi en relisant* : `Session.bind` écrit `bound` après le retour de `bindService` ; une réponse
  arrivée avant laisse la connexion ouverte.
- *Écarté* : l'écran Gemini de l'application Google de l'image, sans compte, ne pose pas ces questions
  (quatre lancements complets, tous normaux) : il ne peut pas servir à reproduire la panne.
- *Comment* : d'abord un test qui échoue (`accounts-demo` : plusieurs `getAccountsByTypeAndFeatures`
  simultanés, répétés, avec un délai) ; puis un seul verrou pour chaque opération d'`ActiveServices`,
  envois vers les processus compris, les connexions locales prévenues après, dans l'ordre. *Effort* : S à M. *Utilisateur* : pour
  l'essai final de Gemini.

**Test en échec : `e2e-process-gmscore-add-account-single-process`.** Le sélecteur de compte
s'ouvre au lieu de l'écran d'ajout, et cela arrive aussi avec l'ancien code. Hypothèse à
vérifier, non établie : un compte ou un état gardé dans un dossier de données que le test partage
avec les essais manuels. *Effort* : S à M. *Utilisateur* : non.

**Message FCM reçu par une application** : c'est le critère de sortie de G5 dans l'ADR-002. La
connexion MCS est prouvée (`net-gmscore-fcm`), mais aucun message n'a été poussé. Il faut un
projet Firebase (identifiants d'expéditeur) et une application d'exemple qui s'enregistre.
*Effort* : M. *Utilisateur* : **oui** (projet Firebase).

**Connexion MCS persistante.** Le heartbeat de 300 s est vu. Pas vérifiés : la tenue sur des
heures, la reconnexion quand l'hôte perd le réseau. `ConnectivityService` ne suit ni les adresses,
ni les routes, ni la perte du réseau de l'hôte. Une alarme ne se déclenche que tant qu'AnyAndroid
tourne (`AlarmService`). *Effort* : M. *Utilisateur* : non (réseau seulement).

**Play Integrity, SafetyNet, DroidGuard.** Garde-fou de l'ADR-002 §5 : aucun contournement, aucune
usurpation d'empreinte. Les applications qui exigent l'intégrité de l'appareil (banques, une
partie du streaming) **resteront refusées**. Ce qu'il reste à faire : faire tourner DroidGuard
honnêtement (`__progname` lui est déjà fourni) et dire dans le README quel verdict on obtient.
*Utilisateur* : l'enregistrement officiel de l'identifiant GSF auprès de Google est sa décision.

**Applications Google : Maps et YouTube jamais essayées.** Gmail montre les messages du compte (27 décembre,
à la main avec le propriétaire ; ni envoi ni pièce jointe essayés). Maps demande OpenGL ES. YouTube demande MediaCodec
(H.264, VP9 ou AV1) et la vidéo sur `Surface`. *Effort* : M par application, sans compter GL et
les codecs. *Utilisateur* : APK venus de l'image GMS ou fournis par lui, et un compte.

**Écarts des processus multiples (ADR-011, ADR-012).**
- Les diffusions implicites exemptées (`BOOT_COMPLETED`…) ne vont qu'à l'application lancée
  (`BroadcastQueue.java:52`). *M*.
- MediaProvider met environ 20 s à démarrer (plus sous `ctest -j6`). Pistes : le démarrer en
  arrière-plan au « boot », lire les APEX à la demande (STATUS, « Problèmes connus » : environ
  3 s par index). *M*.
- L'ANR est seulement journalisé. Les processus inutilisés ne sont jamais arrêtés. Chaque
  processus démarre un runtime complet (pas de zygote). *M*.
- `AccountService` ne compare pas les signatures des uid comme le fait AOSP. Avec plusieurs
  comptes, `getAccountByTypeAndFeatures` rend `ERROR_CODE_UNSUPPORTED_OPERATION` (il faudrait
  `ChooseAccountActivity`). *S à M*.
- Les superpositions RRO de l'image ne sont pas appliquées. Le stockage aconfig des APEX n'est
  pas servi (HANDOFF §11). *S à M*.

### 2.3 Hors des étapes, mais nécessaire à l'objectif

**OpenGL ES, EGL, Vulkan.** Depuis le 23 décembre, GLES tourne sur l'OpenGL du pilote
([ADR-014](adr/ADR-014-opengl-es.md)) : EGL10, EGL14, EGL15, EGLExt, GLES 1.x à 3.0, `GLUtils`, `SurfaceView` (e2e
`process-gl-*`). Depuis le 24 décembre, `libEGL`, `libGLESv2` et `ANativeWindow` servent aussi le code
natif x86_64 et arm64, et `NativeActivity` fonctionne (e2e `process-gl-native*`, `process-native-activity*`).
Gallery2 et `SurfaceTexture` aussi depuis le 25 décembre (e2e `process-gallery-*`, `process-surface-texture`).
Restent : un vrai jeu (critère de GL3), les images EGL, `TextureView` (décision), Vulkan. Défauts connus : HANDOFF §8.5. *Effort* : XL.

**Codecs média.** `MediaCodec` décode AAC et H.264 sur Media Foundation depuis le 23 décembre
(`framework_media_codec.cpp`, `media_codec_mf.cpp`, e2e `host-media-codec`), et MP3 sans elle depuis le
25 décembre, Vorbis, FLAC et PCM depuis le 26, Opus depuis le 27 ; `MediaPlayer` et `MediaExtractor` lisent MP4 (fragmenté
aussi), M4A, ADTS, MP3, Ogg (Vorbis, Opus), WAV, FLAC, Matroska et WebM (e2e `host-media-*`,
`process-media-player-*`). La sortie vidéo sur une `Surface` est faite depuis le 25 décembre (e2e `process-video*`,
`process-native-video*`), celle de `MediaPlayer` et de `VideoView` aussi (e2e `process-video-view`,
`process-media-player-video`). Restent : MPEG-2 TS, le décodage au fil de l'eau, la vitesse de lecture et les
sous-titres de `MediaPlayer`, ses flux réseau, les encodeurs, VP8/VP9,
AV1, HEVC, `VolumeShaper`, les effets. *Comment* : Media Foundation de Windows, ou libvpx
et dav1d. *Effort* : L à XL.

**Matériel.**
- Caméra : aucune (`getNumberOfCameras` = 0) ; Media Foundation vers une HAL Camera2. *XL*.
- Capteurs : absents (`SystemSensorManager`) ; API Sensor de Windows. *M*.
- Position : seul le fournisseur `passive` existe ; `Windows.Devices.Geolocation`. *M*.
  *Utilisateur* : autorisation de position côté Windows.
- Bluetooth, téléphonie : absents par choix (« appareil sans… ») ; Wi-Fi présent mais éteint, sans
  `wifiscanner` ni Wi-Fi Direct. Priorité basse.

**Intégration Windows.**
- Presse-papiers : service `clipboard` fait le 22 décembre (e2e `process-clipboard`).
- IME : `InputMethodService` n'a aucune méthode de saisie. La saisie composée (accents morts,
  CJK, emoji) demande TSF ou IMM. *M à L*.
- Accessibilité : il faudrait un pont vers UI Automation. *L*.
- Notifications : montrées par Windows depuis le 23 décembre (bulles de la zone de notification,
  clic vers le `contentIntent`). Restent les actions, l'icône de l'application et les vrais toasts
  de Windows, qui demandent un AppUserModelID, donc un paquet installé. *M*.
- Fenêtres : une seule fenêtre Win32. Elle ne change pas de forme à la rotation, et redimensionner
  ne change pas la configuration. Les activités translucides sont gérées (23 décembre), pas les tâches en
  fenêtres séparées, ni `singleInstancePerTask`, ni les documents récents. *L*.

**Permissions.** Les demandes à l'exécution passent par le vrai `PermissionController` de
l'image depuis le 23 décembre (STATUS, « Permissions d'exécution »). Il reste : les permissions
restreintes, « Only this time » à durée limitée, la révocation qui tue l'application, les modes
d'`appops` gardés entre deux exécutions, les octrois par défaut des paquets de l'image d'après
`default-permissions` et les rôles, l'écran de réglage des permissions d'une application. *S à M*.

**Lanceur et produit pour le grand public.**
- Aujourd'hui, tout se lance par une ligne de commande `exec --bootclasspath … --system-image …`.
  Il n'y a pas d'écran d'accueil (« sans écran d'accueil à montrer, le processus se termine »).
- Il faudrait : un installateur (MSIX ou autre), l'association des `.apk`, des raccourcis dans le
  menu Démarrer par application, et la récupération guidée de la GSI (plusieurs Go, licence que
  l'utilisateur accepte).
- *Effort* : L. *Utilisateur* : décisions (forme de distribution, certificat de signature).

**Performance.** Le bytecode est interprété, sans JIT. Chaque processus refait l'amorçage ; le processus
principal de l'application le fait pendant que `system_server` démarre (ADR-011, P6). *Mesuré le 23 décembre* (`tools/dev/sample.cpp`,
profileur par échantillonnage) : le premier poste n'était pas l'interpréteur mais l'ouverture des
modules APEX (66 % du temps de calcul du démarrage de DeskClock : décompression des `.capex` et
CRC). Après inflate par table et boucle rapide, CRC par PCLMULQDQ, image des APEX lue en place,
chaînes DEX ASCII sans conversion, caches en ligne des appels et registres sans allocation :
basic-activity jusqu'à sa 1re image 20,8-21,7 s -> 8,4-9,3 s, DeskClock jusqu'à `onResume`
13,6 s (23,2 s au premier lancement) -> 5,8 s (24 décembre, 3 paires alternées, machine au repos, même image). Les `.capex` décompressés sont
gardés d'un lancement à l'autre depuis le 24 décembre (`--apex-cache`, ADR-005). DeskClock jusqu'à `onResume` : de
5,7 s à 3,9 s (trois paires alternées ; 7,9 s au lancement qui remplit le cache), sortie identique.
Le 25 décembre (HANDOFF §8.4) : sa première image de 3,9 s à 1,83 s, et de 2 268 à 1 020 Mio engagés au plus haut.
*Comment*, pour la suite : mesurer le débit de l'interpréteur sur une application lourde, puis un JIT x86_64 ou
une compilation à l'avance ; ensuite seulement une image du tas et des classes du framework, si
l'initialisation des classes domine encore. *Effort* : XL.

**Sécurité et isolation.** Le modèle de menaces traite le code Android comme non fiable. Pourtant,
le code natif des `.so` tourne directement dans le processus, avec tous les droits de l'utilisateur
Windows. *Comment* : AppContainer ou un jeton à faible intégrité par processus d'application, puis
réexaminer le bac à sable du VFS. *Effort* : L. *Utilisateur* : décision (cela peut casser
WebView2 et le réseau).

**Licence** : « à décider » (README ; Apache-2.0 envisagée par l'ADR-002, D3). Rien ne peut être
distribué avant. *Utilisateur* : **oui**.

### 2.4 Tests et outillage

- Des tests dépassent leur délai sous la charge de `ctest -j6` (MediaProvider, GmsCore à quatre
  processus). `PROCESSORS` existe déjà dans `tests/CMakeLists.txt`. À ajouter : un
  `RESOURCE_LOCK` pour les tests GmsCore et MediaProvider, et des délais revus. *S*.
- La CI Windows n'a que la configuration à 27 suites. Le vrai framework ne se vérifie qu'en local
  (119 appels `aa_e2e` dans `tests/CMakeLists.txt`). Un exécuteur auto-hébergé avec les entrées
  Android changerait cela. *M*. *Utilisateur* : machine et décision.
- M3 n'a aucun test automatique (il faut un compte). Le garder manuel, en le documentant dans
  STATUS.
- `tools/progress.py` : chiffres codés en dur, SVG non échappé, lien vers un autre compte
  (HANDOFF §11). *S à M*.

## 3. Priorités recommandées

*Liste du 22 décembre, gardée pour suivre ce qui est fait. L'ordre à suivre est celui de
[HANDOFF.md](HANDOFF.md) §9.*

L'ordre suit la valeur pour l'objectif : d'abord la robustesse de ce qui existe, puis le Play
Store qui installe, puis les applications natives ARM, puis les manques qui bloquent des familles
entières d'applications.

1. **Réparer `e2e-process-gmscore-add-account-single-process`** (S/M). Sans utilisateur. **Fait** :
   vert dans la campagne complète du 24 décembre.
2. **Supprimer les dépassements de délai sous `ctest -j6`** (verrous de ressources, délais) (S).
   Sans utilisateur.
3. **Sessions de `PackageInstaller` et installation à l'exécution**, avec un e2e qui installe un
   APK local puis le lance (L). Sans utilisateur. **Fait le 22 décembre** (e2e `process-install`).
4. **Combler l'ABI ARM64** (structures par valeur, HFA, plus de huit flottants, `%n$`, `fenv`,
   masque de `sigsetjmp`), avec des tests unitaires (M). Sans utilisateur. **Fait le 22 décembre**.
5. **Essayer trois ou quatre autres applications F-Droid ARM seulement** et corriger ce qu'elles
   révèlent (M). Sans utilisateur. **Fait le 23 décembre** : Vanilla, Square Chess, CrossWords,
   GoDroid (e2e `process-*-arm64`) ; elles ont apporté `PathMeasure`, JPEG/WebP/GIF/BMP,
   `Bitmap.getColorSpace` et `compress`, `Surface.copyFrom(BLASTBufferQueue)` et les exécutables
   natifs lancés par `ProcessBuilder` (e2e `host-exec`, `host-exec-arm64`).
6. **Signaux nés des fautes (x86_64 et invité ARM64), minuteries, gestionnaires de l'invité** (L).
   Sans utilisateur. **Fait** : fautes des bibliothèques x86_64 le 22 décembre, minuteries le 26, invité ARM64 le 27.
7. **Mémoire partagée** (`SharedMemory`, ashmem, `memfd`, blobs de `Parcel`) (L). Sans
   utilisateur. **Fait le 23 décembre**, blobs de `Parcel` compris.
8. **Diffusions implicites exemptées vers tous les paquets ; MediaProvider démarré en
   arrière-plan** (M). Sans utilisateur.
9. **`clipboard` et notifications vers Windows** (M). Sans utilisateur. `clipboard` fait le
   22 décembre (e2e `process-clipboard`), notifications le 23 décembre (e2e
   `process-deskclock-windows-notification`).
10. **Demandes de permissions à l'exécution** par le `PermissionController` de l'image (M). Sans
    utilisateur. **Fait le 23 décembre** (e2e `process-permission-dialog`, `-allow`, `-restart`,
    `-deny`) ; restent les cas listés en §2.3.
11. **ADR OpenGL ES** (ANGLE ou rendu logiciel), puis EGL et GLES2 jusqu'à Gallery2 (XL). Sans
    utilisateur pour l'ADR et le prototype ; il approuve la dépendance. ADR écrite le 23 décembre
    ([ADR-014](adr/ADR-014-opengl-es.md)) : GLES sur l'OpenGL du pilote (WGL), sans dépendance à
    télécharger ; ANGLE reste une option à approuver.
12. **MediaCodec sur Media Foundation** (AAC, H.264) (L). Sans utilisateur. **Fait le 23 décembre**
    en mode ByteBuffer, synchrone et asynchrone (e2e `host-media-codec`, tests unitaires `media_*`) ;
    `MediaExtractor` fait le même jour ; sortie sur une `Surface` faite le 25 décembre ; restent les encodeurs (voir
    « Codecs média »).
13. **Le Play Store : parcourir le catalogue, installer une application gratuite** (M, après le
    point 3). **Avec l'utilisateur** (compte, réseau).
14. **Un message FCM reçu par une application d'exemple** : critère de sortie de G5 (M). **Avec
    l'utilisateur** (projet Firebase).
15. **Gmail, depuis l'image GMS** (M). **Avec l'utilisateur** (compte).
16. **Profilage et chemins rapides de l'interpréteur**, puis étude d'un JIT ou d'une image
    préchargée (XL). Sans utilisateur.
17. **IME par TSF et fenêtres multiples redimensionnables** (L). Sans utilisateur.
18. **Lanceur, installateur, raccourcis Windows** (L). **Décisions de l'utilisateur**.
19. **Isolation par AppContainer** (L). **Décision de l'utilisateur**.
20. **Licence du projet** (S). **Décision de l'utilisateur**.

## 4. Risques et inconnues

- **Intégrité et comptes** : un appareil honnête « AnyAndroid » n'est pas certifié. Google peut
  limiter certaines fonctions du compte sur un appareil non enregistré. Des connexions
  automatisées pourraient faire signaler le compte : les vérifications qui touchent un vrai
  compte restent manuelles.
- **Côté serveur de Google** : le checkin, MCS et les API du Play Store peuvent changer sans
  préavis. Les tests réseau (`AA_NETWORK_TESTS`) sont par nature instables (exemples dans STATUS :
  coupure du Wi-Fi, « No service »).
- **Juridique** : licence GSI, conditions des GApps, aucun binaire Google dans le dépôt. La
  licence du projet n'est pas choisie, ce qui bloque toute distribution.
- **OpenGL** : la voie choisie (pilote de la machine, ADR-014) dépend du GPU et n'est essayée que sur une
  seule machine. HWUI et les applications
  supposent souvent un GPU ; le coût réel est inconnu.
- **Performance** : même complètes, les applications lourdes pourraient rester trop lentes avec un
  interpréteur et une traduction ARM de ×2 à ×5. Le démarrage est mesuré (voir « Performance »
  plus haut) ; le débit de l'interpréteur sur une application lourde ne l'est pas encore.
- **Mécanismes propres à Windows** : la correction de `%fs` par VEH vers les emplacements TLS du
  TEB, `QueueUserAPC2` (Windows 11) et `WSADuplicateSocketW` lient le projet à Windows 10 ou 11
  récents. Ils sont fragiles face à du code qui se protège (anti-triche, DRM).
- **Dépendances tierces** (dynarmic, Expat, BoringSSL…) : il faut suivre leur entretien et leurs
  failles.
- **Mémoire** : un runtime complet par processus et quatre processus pour GmsCore. Sur une machine
  modeste, la consommation n'a pas été mesurée.
- **Couverture** : la CI publique ne voit pas le vrai framework. Une régression peut passer
  inaperçue entre deux campagnes locales complètes.
