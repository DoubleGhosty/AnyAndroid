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
| G4 Couche native ELF | 95 % | le reste de `libandroid` et de `libmediandk`, un vrai `dlclose`, un espace de noms par chargeur de classes |
| G5 microG puis GApps | 77 % | critère de l'ADR-002 rempli le 28 décembre (**notification FCM reçue**) ; restent la solidité (Gemini, Maps et YouTube avec un compte, mises à jour et désinstallation depuis le magasin), les services incomplets, les écarts entre processus |
| **Total pondéré** | **≈ 94 %** | |

Le but (README, STATUS) : un APK s'ouvre comme un programme Windows ordinaire, dans sa fenêtre,
sans machine virtuelle ni émulateur, Google Play Services compris. Les pourcentages mesurent le
plan des ADR. **Ils ne couvrent pas** plusieurs sujets sans lesquels un utilisateur ordinaire ne
pourra pas s'en servir : OpenGL ES, codecs média, performance, installateur, lanceur,
notifications Windows, isolation. Ces sujets sont regroupés en §2.3. Une fois G4 et G5 à 100 %,
le projet restera un prototype de recherche tant qu'ils ne sont pas traités.

## 2. Par étape

### 2.1 G4 : code natif (95 %)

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
  l'invité ARM64 et `sigaltstack` pour lui (27). Un processus qui en meurt dit où (28, e2e `native-host-fault`). Un
  signal atteint un fil bloqué dans une attente de bionic (1er janvier).
- *Manque* : une faute dans une fonction de l'hôte appelée par une bibliothèque (`memcpy(NULL, …)`, `strlen` d'un
  pointeur faux) termine le processus au lieu d'être un signal, dans les deux architectures. `sigaltstack` en x86_64 :
  un débordement de pile y reste fatal. Un fil qui attend dans le runtime (`Object.wait`, `park`) ne prend un signal qu'à
  la fin de son attente. Pas d'exception C++ qui traverse des cadres de l'hôte. Aucun signal ne vient
  d'un autre processus (ADR-009, « Écarts restants »).
- *Pourquoi* : Breakpad/Crashpad (rapports de plantage) et les machines virtuelles embarquées (JavaScriptCore,
  Hermes, mono) se servent de `SIGSEGV`.
- *Comment* : dans le gestionnaire vectorisé (VEH) de `runtime/bionic/signals.cpp`, remonter de la fonction de l'hôte
  à son appelant pour les fonctions sans verrou (`mem*`, `str*`). Entre processus : une trame sur le canal de
  `process_ipc.cpp`.
- *Effort* : M. *Utilisateur* : non.

**Constructeurs d'une bibliothèque sous le verrou du runtime.**
- *Fait le 28 décembre* : `JNI_OnLoad` tourne sans le verrou (STATUS G4).
- *Manque* : les fonctions de `DT_INIT` et `DT_INIT_ARRAY` (objets C++ globaux) tournent encore avec, que la
  bibliothèque soit chargée par Java ou par `dlopen`. Un constructeur qui lance un fil et l'attend se bloque si ce fil
  touche à un fichier, à un socket ou à JNI. Aucune application essayée ne le fait.
- *Comment* : `Linker::construct` sans le verrou, et un verrou récursif propre au `Linker`, comme `g_dl_mutex` de
  bionic : il protège la liste des bibliothèques et fait attendre celui qui demande une bibliothèque en construction.
  Ne jamais attendre ce verrou-là en tenant celui du runtime.
- *Effort* : S. *Utilisateur* : non.

**Mémoire partagée.**
- *Fait le 23 décembre* : ashmem, `memfd_create`, `android.os.SharedMemory` et les blobs de
  `Parcel` (plus de 16 Kio : région partagée passée par descripteur, e2e `host-processes`).
- *Fait le 28 décembre* : `AHardwareBuffer` et `EGLImage`, dans un seul processus.
- *Manque* : un `AHardwareBuffer` ou une `Surface` envoyés à un autre processus. Une projection `mmap`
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
  nôtres (une bibliothèque dont un symbole manque ne se charge pas). Le 28 décembre : `libm` 286/286,
  `libaaudio` 89/89, `libOpenSLES` 56/56, `libc` 1454/1454, `libz` 97/99, `liblog` 19/56, `libdl` 12/12,
  `libjnigraphics` 39/39, `libandroid` 400/459 (443 le 2 janvier), `libmediandk` 273/379, `libEGL` 54/79, GLES 2/3 409/846 ; le 29, `libcamera2ndk` au complet ; rien pour `libvulkan`, `libbinder_ndk`,
  `libamidi` et `libsync`. L'image exporte aussi des symboles que le NDK n'offre pas aux
  applications (marqués `systemapi` ou `llndk` dans les fichiers `.map.txt` d'AOSP) : les deux qui manquent à `libz`
  et les 37 qui manquent à `liblog`.
- *Manque à `libc`* : aucun symbole, mais `fork`, `popen` et `system` échouent (pas de shell, pas de copie d'un
  processus), et `exec` ne marche que dans un programme lancé seul. Des fichiers : dates d'accès et
  fractions de seconde, droit d'exécution, vrais verrous `fcntl` et `FileChannel.lock`.
- *Manque au son natif* : entrée rapide (MMAP), choix de l'appareil et effets de capture, sources URI, descripteur et
  `AndroidBufferQueue` d'OpenSL ES, effets, `AcquireJavaProxy`, vitesse sans changement de hauteur, liste des
  périphériques (`getDeviceIds`), rappels de déconnexion et de routage, essai d'un jeu réel sous Oboe ou FMOD.
- *Manque* : dans `libjnigraphics`, plus de 8 bits par composante pour F16, 1010102 et les PNG de 16 bits, et les
  `Bitmap` HARDWARE. `AStorageManager` ne monte aucun OBB (`StorageService.mountObb`). `libandroid` a
  `ALooper`, `ANativeWindow`, `ANativeActivity`, `AInputQueue`, `AAssetManager`, `AConfiguration`,
  `AChoreographer` et `ASensorManager` (les capteurs depuis le 1er janvier) depuis le 24 décembre ; les
  polices, `AHardwareBuffer` et les petites familles depuis le 28, `ASurfaceControl` depuis le 2 janvier ; il lui manque les entrées
  d'une fenêtre imbriquée (`AInputReceiver`, `AInputTransferToken`) et `AMemoryBudgetManager`. Des couches : la région abîmée, le HDR,
  la cadence et l'heure d'affichage demandées sont sans effet, et aucune barrière n'est rendue. `libmediandk` a
  `AMediaFormat`, `AMediaCodec` et `AMediaExtractor` depuis le même jour, et la sortie vers une `Surface` depuis le
  25 décembre ; `AImageReader` et `AMediaMuxer` depuis le 28 ; les encodeurs depuis le 29 ; il lui manque `AMediaCrypto` et `AMediaDrm`. Relevé du
  24 décembre : CameraX, Mapbox, OpenCV et WebRTC se chargent ; il manque `libdataloader.so` à une
  bibliothèque du Play Store.
- *Comment* : `runtime/bionic/jnigraphics.cpp` et `looper.cpp` servent de modèles ;
  `anyandroid native load <apk|.so>` donne la liste exacte des symboles manquants.
- *Effort* : M pour `libandroid`. Le reste de `libmediandk` dépend des codecs (§2.3). *Utilisateur* : non.

**Chargeur ELF.** `dlclose` ne décharge rien. Les bibliothèques d'une application partagent un seul espace de noms (un par chargeur de
classes sur Android) ; de celles de `/system`, elle n'atteint que `libicu.so`. *Effort* : M. *Utilisateur* : non.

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

### 2.2 G5 : services Google (77 %)

**Le Play Store installe des applications.**
- *État* : connecté à un compte le 22 décembre, à la main (M3 de l'ADR-012). Le 27 décembre, avec le
  propriétaire et à la main, Gemini et Google Tasks installés depuis le Play Store ; Tasks s'affiche,
  Gemini charge son contenu, sauf un lancement (sujet suivant). Aucun e2e ne refait ce parcours.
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

**Revoir Gemini avec le propriétaire.** Le 27 décembre, un lancement a vu toutes ses requêtes expirer : la vérification
d'éligibilité du compte attendait sans fin trois `AccountManager.getAccountsByTypeAndFeatures` posées ensemble. Le défaut
d'`ActiveServices` qui perdait ces questions est reproduit et corrigé le 28 (STATUS, « Questions perdues aux services
liés »). *Manque* : le lancer plusieurs fois avec le compte, puis lui poser une question. L'écran Gemini de
l'application Google de l'image, sans compte, ne pose pas ces questions : il ne peut pas servir. *Effort* : S.
*Utilisateur* : **oui**.

**Message FCM reçu par une application** : critère de sortie de G5 dans l'ADR-002, **fait le 28 décembre**, à la main, avec
le projet Firebase du propriétaire (STATUS, « Un message Cloud Messaging reçu »). *Manque* : un message reçu application
fermée, les messages de données en grand nombre, la durée. *Effort* : S. *Utilisateur* : oui, pour l'envoi.

**Connexion MCS persistante.** Le heartbeat de 300 s est vu. Pas vérifiés : la tenue sur des
heures, la reconnexion de GmsCore quand le PC perd puis retrouve le réseau (`ConnectivityService` le
dit aux applications depuis le 28 décembre ; une vraie coupure n'a pas été essayée). Une alarme ne se déclenche que tant qu'AnyAndroid
tourne (`AlarmService`). *Effort* : M. *Utilisateur* : non (réseau seulement).

**Play Integrity, SafetyNet, DroidGuard.** Garde-fou de l'ADR-002 §5 : aucun contournement, aucune
usurpation d'empreinte. Les applications qui exigent l'intégrité de l'appareil (banques, une
partie du streaming) **resteront refusées**. Ce qu'il reste à faire : faire tourner DroidGuard
honnêtement (`__progname` lui est déjà fourni) et dire dans le README quel verdict on obtient.
*Utilisateur* : l'enregistrement officiel de l'identifiant GSF auprès de Google est sa décision.

**Applications Google.** Gmail montre les messages du compte (27 décembre, à la main avec le propriétaire ; ni envoi ni
pièce jointe essayés). Maps et YouTube marchent sans compte (28 décembre, à la main ; STATUS, « Google Maps et YouTube »).
*Manque* : leur compte ; dans Maps, itinéraires et position ; dans YouTube, le son écouté et le plein écran. Appels de
service encore sans réponse dans YouTube : `startWatchingActive` (`appops`), `getHistoricalProcessStartReasons`,
`requestPackageChecksums` (volumes, spatialisation, barres du système et suivi du clavier répondent depuis le 28 décembre ;
YouTube n'a pas été relancé depuis). *Effort* : S à M. *Utilisateur* : un compte.

**Services récents, écarts connus.** Sessions multimédias : appui long, écouteurs de notifications, media2.
Volumes : « Ne pas déranger », panneau du volume, sorties autres que le haut-parleur. Barres du système : rien ne les dessine
(SystemUI). Identité partagée : pas de migration vers une identité propre.
Visibilité des paquets : appliquée au moteur vocal et, dans `queryIntentServices` sans paquet, aux applications installées
(`PackageVisibility`) ; restent les paquets de l'image, les autres requêtes, la visibilité née d'une interaction. `queryIntentServices`
sans paquet ne rend pas les services des paquets de l'image (un moteur vocal d'une image Google, par exemple). Trafic et batterie : aucune mesure dans le temps.
Heure et fuseau : seulement ceux de Windows. `blob_store` absent. *Effort* : M.
*Utilisateur* : non.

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

**Le dessin accéléré.** Android dessine aujourd'hui par le chemin logiciel de `ViewRootImpl` (ADR-006), comme un appareil sans carte
graphique : `View.draw` y ignore la découpe au contour (`clipToOutline`), les ombres d'élévation, les révélations circulaires et
`RenderEffect`. Cela se voit partout : tout dialogue Material 3 a des coins carrés (trouvé le 2 janvier sur celui de `PackageInstaller`),
les cartes et boutons flottants n'ont pas d'ombre ; `TextureView` ne montre rien. *Comment* : donner au framework son `HardwareRenderer`
(`nCreateProxy`, `nSyncAndDrawFrame`…) sur les images que `RenderNode` et `RecordingCanvas` enregistrent déjà, avec les règles de HWUI
(`RenderNodeDrawable::setViewProperties`, `RenderNodeAnimator`, ombres de `SkShadowUtils`, déjà dans `runtime/third_party/skia`), toujours
en logiciel. Les images de référence des e2e changent : les relire une à une. *Effort* : L. *Utilisateur* : non.

**Créer un PDF.** Lire et modifier un PDF marche depuis le 2 janvier (`PdfRenderer`, `PdfEditor`), imprimer aussi. `PdfDocument`, « exporter
en PDF », lève `UnsatisfiedLinkError`. *Comment* : reprendre `src/pdf` de Skia à l'étiquette du dépôt (48 fichiers, 450 Ko, même
licence) ; `SkPicture` enregistre déjà chaque page. Une application qui imprime ce qu'elle dessine elle-même (`PrintedPdfDocument`) en a
besoin aussi : les photos, et « Print » dans la feuille de partage (`com.android.bips`, essayé le 2 janvier). *Effort* : S. *Utilisateur* : accepter l'ajout de ces sources de Skia, et imprimer un courriel depuis Gmail.

**OpenGL ES, EGL, Vulkan.** Depuis le 23 décembre, GLES tourne sur l'OpenGL du pilote
([ADR-014](adr/ADR-014-opengl-es.md)) : EGL10, EGL14, EGL15, EGLExt, GLES 1.x à 3.0, `GLUtils`, `SurfaceView` (e2e
`process-gl-*`). Depuis le 24 décembre, `libEGL`, `libGLESv2` et `ANativeWindow` servent aussi le code
natif x86_64 et arm64, et `NativeActivity` fonctionne (e2e `process-gl-native*`, `process-native-activity*`).
Gallery2 et `SurfaceTexture` aussi depuis le 25 décembre (e2e `process-gallery-*`, `process-surface-texture`).
Restent : un vrai jeu (critère de GL3), `TextureView` (décision), Vulkan. Défauts connus : HANDOFF §8.5. *Effort* : XL.

**Codecs média.** `MediaCodec` décode AAC et H.264 sur Media Foundation depuis le 23 décembre
(`framework_media_codec.cpp`, `media_codec_mf.cpp`, e2e `host-media-codec`), et MP3 sans elle depuis le
25 décembre, Vorbis, FLAC et PCM depuis le 26, Opus depuis le 27 ; `MediaPlayer` et `MediaExtractor` lisent MP4 (fragmenté
aussi), M4A, ADTS, MP3, Ogg (Vorbis, Opus), WAV, FLAC, Matroska et WebM (e2e `host-media-*`,
`process-media-player-*`). La sortie vidéo sur une `Surface` est faite depuis le 25 décembre (e2e `process-video*`,
`process-native-video*`), celle de `MediaPlayer` et de `VideoView` aussi (e2e `process-video-view`,
`process-media-player-video`). Restent : MPEG-2 TS, le décodage au fil de l'eau, la vitesse de lecture et les
sous-titres de `MediaPlayer`, ses flux réseau, `VolumeShaper`, les effets. `MediaMetadataRetriever`, `ToneGenerator`, `ImageReader`, `ImageWriter` et `MediaMuxer` (MP4) marchent depuis le
28 décembre. Classes de `android.media` encore sans code natif :
`AudioEffect`, `Visualizer`, `MediaSync`, `MediaDrm`,
`MediaCrypto`, `JetPlayer`. Les encodeurs AAC, H.264 et HEVC et `MediaRecorder` marchent depuis le 29 décembre. Restent :
les encodeurs AMR WB (bibliothèque VisualOn d'AOSP, à approuver ; l'AMR NB marche depuis le 29 décembre), Opus et FLAC, l'écriture Ogg et WebM. *Effort* : M.
VP8, VP9, AV1, HEVC, MPEG-4 et H.263 sont décodés depuis le 28 décembre par les bibliothèques d'AOSP. Il reste de ce
côté l'assembleur de libvpx (nasm : toutes les fonctions rapides de VP8, la prédiction interne et les copies de VP9 en
8 bits), la sortie P010 et les métadonnées HDR. *Effort* : S pour nasm, M pour P010 et HDR. *Utilisateur* : accepter
nasm comme outil de construction.

**Partager et ouvrir avec.** La feuille de partage de l'image et « Ouvrir avec » marchent depuis le 2 janvier (e2e `process-share*`,
`process-open-with*`). Restent : la vérification des domaines pour les liens web (`DomainVerificationService` et le `StatementService` de
l'image, qui lit `assetlinks.json`), *M* ; partager vers les applications de Windows, *M* ; les contacts suggérés (`ShortcutManager` rend une liste vide), *S* ; dire qu'un composant a changé (`ACTION_PACKAGE_CHANGED`), *S*.

**Installer et désinstaller, la suite.** Désinstaller et mettre à jour marchent depuis le 2 janvier (e2e `process-uninstall*`,
`process-update*`). Restent : les applications de l'image, l'archivage, *M*. *Utilisateur* : désinstaller et mettre à jour depuis le
Play Store. *S*.

**Garder les réglages de notification.** Les canaux qu'une application a créés sont perdus quand AnyAndroid redémarre ; Android les
garde, avec les réglages par application, dans `notification_policy.xml` (`PreferencesHelper`). *S*.

**Windows Hello.** `BiometricPrompt`, le code de l'appareil et les clés qui l'exigent marchent depuis le 2 janvier sur des réponses simulées
(e2e `process-hello*`). *Utilisateur* : configurer Windows Hello, puis `tools/dev/try-hello.sh`, `confirm` et `keys`. *S*. Reste à chiffrer
le fichier du Keystore (DPAPI, ou une clé de Windows Hello), *M*, et les clés d'accès (`CredentialManager`, WebAuthn), *M*.

**Reconnaître la parole.** Fait le 2 janvier sur les reconnaisseurs de Windows (`com.anyandroid.stt`), jamais avec un vrai micro.
Restent : sessions segmentées, mots favorisés et détection de la langue si une application les demande (*M*) ; passer par le Binder
reçu dans les services de l'hôte qui reconnaissent un processus à `getCallingPid()` dans un appel `oneway` (`finishReceiver`…), puis
mettre ce pid à 0 dans le premier processus aussi (`process_ipc.cpp`, *M*). *Utilisateur* : dicter dans une vraie application. *S*.

**Microphone.** Essayer le vrai micro du PC (à la main, avec le propriétaire), puis une application d'appel ou un
dictaphone. Effets de capture, historique partagé, direction du micro. *Effort* : S pour l'essai, M pour le reste.

**Opérations des permissions.** `startWatchingActive`, `startWatchingNoted` et `startWatchingStarted`, capacités reçues
par une liaison, importance réelle des processus (`getUidProcessState` et `UidObserver` disent toujours TOP). *Effort* : M.

**Matériel.**
- Caméra : faite le 29 décembre avec une source simulée. *Utilisateur* : essayer la vraie webcam (`tools/dev/try-camera.sh`). *S*.
  Puis le branchement à chaud annoncé, l'interrupteur de confidentialité, plusieurs webcams, RAW et retraitement, `TextureView`. *M*.
- Une fenêtre de dialogue qui se ferme prend encore des touchers. *S*.
- Synthèse vocale : faite le 2 janvier. *Utilisateur* : écouter un texte lu par une vraie application, et les fichiers de
  `tools/dev/try-voices.sh`. *S*.
- Capteurs : faits le 1er janvier avec une source simulée. *Utilisateur* : essayer les vrais (`tools/dev/try-sensors.sh`, sur un
  portable ou une tablette). *S*. Puis les capteurs fusionnés (gravité, accélération linéaire), la rotation de l'écran. *M*.
- Position : faite le 29 décembre avec une source simulée. *Utilisateur* : essayer la vraie position du PC
  (`tools/dev/try-location.sh`). *S*. Puis géorepérage (`requestGeofence`), géocodeur, état des satellites. *M*.
- Bluetooth, téléphonie : absents par choix (« appareil sans… ») ; Wi-Fi présent mais éteint, sans
  `wifiscanner` ni Wi-Fi Direct. Priorité basse.

**Intégration Windows.**
- Presse-papiers : service `clipboard` fait le 22 décembre (e2e `process-clipboard`), partagé avec Windows (texte et HTML) depuis le
  1er janvier (`process-clipboard-pc`), images et fichiers depuis le 2 janvier (`process-clipboard-files`, `process-clipboard-uri`).
  Reste un fichier autre qu'une image copié par une application, à donner à Windows. *S*.
- Glisser-déposer : entre vues, entre applications et depuis Windows depuis le 2 janvier (`process-drag`, `process-drag-between`).
  *Utilisateur* : glisser un fichier de l'Explorateur sur la fenêtre. *S*. Reste glisser d'une application vers Windows. *M*.
- Clavier : celui du PC est un clavier physique d'Android depuis le 1er janvier (raccourcis, touches tenues, accents morts ;
  e2e `process-keyboard`).
- Souris : clic droit, survol, molette, pincement et plusieurs doigts faits le 2 janvier (e2e `process-mouse`,
  `process-webview-mouse`). Restent le stylet, l'image de pointeur d'une application et un geste partagé entre deux
  fenêtres. *S*.
- Méthodes de saisie : celles de Windows écrivent dans les champs d'Android depuis le 2 janvier (e2e `process-input-method`,
  `process-settings-compose-field`, `process-webview-input-method`). *Utilisateur* : essayer le panneau des emoji (Windows + point)
  et, s'il en installe une, une vraie méthode de saisie. *S*. Restent le curseur d'une page web (place des candidats), la
  reconversion, le correcteur orthographique. *M*.
- `/proc` et `/sys` : faits le 2 janvier (`process-proc`, `process-native-proc*`). Restent `/proc/self/smaps`, `/proc/self/cgroup`,
  `/proc/sys/kernel/random`, et un fil principal dont `gettid()` vaut `getpid()`. *S*.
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
    `MediaExtractor` fait le même jour ; sortie sur une `Surface` faite le 25 décembre ; encodeurs faits le 29 (voir
    « Codecs média »).
13. **Le Play Store : parcourir le catalogue, installer une application gratuite** (M, après le
    point 3). **Avec l'utilisateur** (compte, réseau).
14. **Un message FCM reçu par une application d'exemple** : critère de sortie de G5 (M). **Fait le 28 décembre**, à la
    main, avec le projet Firebase de l'utilisateur.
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
