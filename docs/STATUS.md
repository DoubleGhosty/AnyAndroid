# État du projet AnyAndroid for Windows

*Mis à jour le 2 janvier 2027.* `main` compte 359 suites (`ctest`, configuration complète) et 634
tests unitaires. **Dernière campagne complète : 359 réussites sur 359 le 2 janvier (1368,36 s). Avant : 357 sur 359 le même jour (1340,31 s) : `e2e-process-device-answers`, un vrai défaut (`AuthService.getAuthenticatorIds` refusait avec un autre message que celui d'Android), et `e2e-process-uninstall-back`, qui supposait l'ordre des lignes de deux processus (corrigés, trois passages chacun). Avant : 341 sur 343 le même jour (1318,21 s) ; les deux échecs venaient des tests : `e2e-process-shared-user`, qui supposait l'ordre des lignes de deux processus, et `e2e-gaps-gms-profile`, dont la référence donnait la taille d'un exemple que `apkgen` écrit maintenant en entier (corrigés, trois passages chacun). Avant : 340 sur 341 le même jour (1386,62 s) : `e2e-net-gmscore-fcm`, un vrai défaut, arrivé avec l'attente sur les tubes de Java (une bibliothèque native qui demandait à ne pas attendre attendait quand même ; corrigé, trois passages). Avant : 330 sur 330 le même jour (1399,91 s). Avant : 327 sur 327 le même jour (1400,09 s). Avant : 326 sur 326 le même jour (1555,49 s). Avant : 321 sur 323 le même jour (1502,75 s) ; les deux échecs venaient des tests : `e2e-host-probe`, dont la référence n'avait pas le nouveau service `textservices` (corrigée, trois passages), et `bionic_network_functions`, qui demandait un même port aux deux protocoles alors que Windows en réserve des centaines de suite (corrigé, trente passages, et la suite unitaire entière rejouée : 613 sur 613). Avant : 311 sur 313 le même jour (1320,15 s) : `process-job-network`, dont la référence supposait l'ordre de deux fils (corrigé, trois passages), et `process-gmscore-add-account-single-process`, où GmsCore plante sur un délai à lui (intermittent, cause non trouvée : HANDOFF §8.2). Avant : 303 sur 303 le 29 décembre (1249,68 s), et le même jour 300 sur 300, 281 sur 281, 279 sur 281 (une image d'OpenGL fausse après un changement de taille, vrai défaut corrigé, et `process-native-record-arm64`, dont la sonde accordait le micro trop tôt), 280 sur 281 (`arm64_whole_signals`, un délai fixe, corrigé), 274 sur 274, et 268 sur 272 (1509,05 s) ; trois essais supportaient mal un PC chargé, et le quatrième (`process-documentsui`) a mené au service `uri_grants` manquant. La veille : 260 sur 260, 258 sur 260 (la référence de `host-probe`, corrigée, et `net-gmscore-fcm`, intermittent : HANDOFF §8.2), 246 sur 246**. Ce qui marche, ce qui n'est pas testé et les défauts connus :
[HANDOFF.md §8](HANDOFF.md).

## Le but final

**Faire tourner Android nativement sur Windows.** Une application Android (APK) doit s'ouvrir comme
un programme Windows ordinaire, dans sa propre fenêtre, sans machine virtuelle, sans émulateur et
sans noyau Linux invité, Google Play Services compris.

Pour y arriver, AnyAndroid rejoue ce que fait un téléphone :

| Couche d'Android             | Ce qu'en fait AnyAndroid                                                          |
|------------------------------|-----------------------------------------------------------------------------------|
| ART (machine virtuelle Java) | Un interpréteur Dalvik écrit en C++ (`runtime/dex-engine`)                         |
| libcore (`java.*`)           | Le **vrai** code d'AOSP, extrait d'une image système. Ses méthodes natives sont réécrites pour Windows |
| framework (`android.*`)      | Le **vrai** `framework.jar` d'AOSP. Ses méthodes natives (libandroid_runtime) sont réécrites pour Windows |
| Bibliothèques natives (.so)  | En cours (G4) : `.so` x86_64 de l'APK chargés par `System.loadLibrary` (shims bionic, JNI, `%fs`, fils natifs) ; `.so` ARM64 par traduction (ADR-013, option `AA_ARM64`) ; ARM 32 bits non pris en charge |
| Services système (Binder)    | Réécrits en Java (`runtime/android-host`) dans un `system_server` à part, processus Windows ; Binder entre processus. Depuis le 23 décembre aussi `clipboard` (e2e `process-clipboard`) et l'installation par `PackageInstaller` (e2e `process-install`) |
| Rendu, fenêtres, saisie      | Rendu logiciel par Skia (le framework dessine, HWUI remplacé), fenêtres et saisie Win32 ; OpenGL ES 2.0 des applications sur l'OpenGL du pilote depuis le 23 décembre (ADR-014, GL1 : `GLSurfaceView`) |
| Google Play Services         | microG, et le vrai GmsCore et le vrai Play Store d'une image GMS (G5 : connexion à un compte faite à la main) |

Le principe est le même qu'avec Wine : on ne réécrit pas Android, on exécute son propre code et on
remplace uniquement la frontière avec le noyau et le matériel.

## Avancement

![Avancement AnyAndroid](badge-overall.svg)
![Pont Framework](badge-bridge.svg)
![Natives Libcore](badge-libcore.svg)

> 📊 **Carte de progression du projet** · Données brutes : [progress.json](progress.json)  
> Généré automatiquement par [`tools/progress.py`](../tools/progress.py) à chaque push sur `main`.

![Carte Treemap d'avancement AnyAndroid](progress.svg)

Les pourcentages sont des estimations de l'effort réalisé dans chaque étape. Ils ne comptent pas
le nombre de fichiers, et ne montent qu'avec une preuve sur le vrai framework ou la vraie libcore
(test e2e, exécution réelle) : un test unitaire qui simule le framework ne suffit pas.

> **Correction du 23 octobre 2026.** Le 17 octobre, une session parallèle avait porté G2 et G3 à
> 100 % et le total à 65 %, sans exécuter le vrai framework (configuration sans R8 ni image
> système). Ces chiffres ont été ramenés à ce qui est vérifié. Le détail est dans
> [HANDOFF.md §13](HANDOFF.md#13-leçons-des-sessions-précédentes-à-ne-pas-reproduire).

| Étape | Contenu                                                    | Avancement | État |
|-------|------------------------------------------------------------|-----------:|------|
| G0    | Mesure des écarts (`gaps`) sur de vrais APK                 | 100 %      | Terminé : [GApps d'Android 17](compatibility/gaps-gapps-android17.md) et [microG](compatibility/gaps-microg.md) mesurés |
| G1    | Runtime : interpréteur, threads, GC, réflexion, JNI         | 100 %      | Terminé ([ADR-003](adr/ADR-003-runtime-threads-gc-jni.md)) |
| G2    | Vraie libcore d'AOSP (Android 17)                           | 100 %      | Terminé le 10 décembre : 0 native de libcore manquante. NIO.2 et `FileChannel` sur VFS, `java.util.zip`, condensés conscrypt et `SecureRandom`, mémoire native émulée, références mises en file et `Cleaner` exécutés comme dans ART ([ADR-004](adr/ADR-004-libcore-aosp.md)). **Réseau** sur Winsock : sockets TCP/UDP de `java.net`, résolution de noms (fichier `hosts` de l'image puis résolveur de l'hôte, refus sans la permission INTERNET comme Android), NIO réseau (`SocketChannel`, `ServerSocketChannel`, `DatagramChannel`, sélecteur `EPoll`, tubes, canaux asynchrones), interfaces (`getifaddrs`), `sendmsg`/`recvmsg` ; **AF_UNIX** (flux, datagrammes, `SOCK_SEQPACKET`, noms abstraits et chemins, `socketpair`, `SCM_RIGHTS`) ; **liens symboliques** dans les zones inscriptibles et `link` refusé comme le fait la politique SELinux d'Android 17 ; **piles d'appels comme ART 17** : fichier et ligne lus dans le `debug_info` des DEX (`Thread.java:2849`, vérifié par un décodeur indépendant), `dex-id-<sha1>` et le pc sans information de débogage, `StackWalker` (`StackStreamFactory`, lots, `getCallerClass`, cadres de réflexion). Vérifié sur la vraie libcore : e2e `host-libcore` (102 lignes : E/S scatter-gather, POSIX résiduel, `MethodHandle` porté d'ART, `invoke-custom`, réflexion par les vraies classes de libcore, annotations, `Proxy`, `VerifyAccess`, fuseaux horaires, `NativeBN`, ICU4J, sérialisation, `InMemoryDexClassLoader`, `chmod` et `setReadOnly` (EACCES, `unlink` d'un fichier en lecture seule), refus d'un DEX inscriptible par `DexClassLoader` (`SecurityException` d'ART, accepté une fois en lecture seule), piles des fils, utilisateurs bionic, NIO.2 de `sun.nio.fs`, `VMDebug`, AF_UNIX, `SCM_RIGHTS`, numéros de ligne, `StackWalker`…), `host-net` (10 lignes) et `host-nio` (10 lignes). `libcore natives --libcore-only` : 1003 natives liées sur 1035 (+24 remplacées par le cœur de la VM, 1 inatteignable, 7 sans implémentation dans Android 17), **0 manquante** ; 0 liaison orpheline. **SAX sur Expat 2.7.1** (la copie d'AOSP, `runtime/third_party/expat`) : les 20 natives d'`ExpatParser` et d'`ExpatAttributes` portées de libcore, vérifiées par 4 lignes de `host-libcore` (espaces de noms, attributs par indice, nom qualifié et URI, DTD, instruction de traitement, commentaire, CDATA, entité interne, entité externe résolue par un `EntityResolver`, message d'erreur d'Expat avec ligne et colonne, exception d'un gestionnaire propagée). **`WatchService` sur inotify** : le système de fichiers virtuel émule inotify(7) (`vfs/inotify.h`) pour les changements que fait le processus (création, écriture, troncature, attributs, suppression, renommage avec cookie, `IN_DELETE_SELF`, `IN_MOVE_SELF`, `IN_IGNORED`, fusion des événements identiques, `IN_Q_OVERFLOW` au-delà de 16384) ; les 8 natives de `LinuxWatchService` sont branchées, vérifiées par la ligne « WatchService » de `host-libcore` et le test unitaire `vfs_inotify_events`. Limites : ni `IN_ACCESS`, `IN_OPEN`, `IN_CLOSE_*`, ni changements faits par d'autres programmes de l'hôte ; une lecture bloquante d'inotify rend `EAGAIN`. **FIFO** : `Os.mkfifo` et `mknod` avec `S_IFIFO` créent un nœud du VFS ; tous les ouvrants d'un nœud partagent un tube (paire de sockets de la boucle locale, comme `pipe`) ; comme `fifo_open` de Linux, la lecture attend un écrivain et l'écriture un lecteur (GIL relâché, compteurs d'ouvertures de `fs/pipe.c`), `O_NONBLOCK` n'attend pas (`ENXIO` pour un écrivain sans lecteur), `O_RDWR` jamais ; fin de fichier quand le dernier écrivain ferme. Vérifié par la ligne « mkfifo » de `host-libcore`. Limites : entre les fils du processus seulement ; un lecteur resté seul garde son tube terminé. **Fils virtuels** : désactivés dans Android 17, comme sur un téléphone. Le drapeau figé `com.android.art.flags.virtual_thread_impl_v1` vaut `false` (lu dans le vrai `framework`) : `ContinuationSupport.isSupported()` est faux, `Thread.startVirtualThread` lève le `NullPointerException` d'Android 17 (`BoundVirtualThread` sans groupe), et `parkVirtualInternal`, `Continuation.doYieldNative`, `enterSpecial`, `acquireThinLockId` et `releaseThinLockId` lèvent `InternalError` là où ART fait avorter le processus (`CHECK(kIsVirtualThreadEnabled)`) ; `setCurrentThreadNative` remplace le fil courant sans changer le porteur, comme `SetCurrentPeer`. Vérifié par les lignes « fils virtuels d'Android 17 » et « setCurrentThreadNative » de `host-libcore`. TLS de conscrypt fait le 11 décembre (vrai conscrypt sur BoringSSL, e2e `host-crypto`) |
| G3    | Vrai `framework.jar` et une application AOSP affichée       | 100 %      | **Terminé le 12 décembre** : plan de l'[ADR-006](adr/ADR-006-demarrage-applications.md) entièrement réalisé (J0 à J10 ; J3 fini le 12 décembre : trace de référence des services v1 dans `host-services`, activités d'autres applications, services qu'appelle Settings, valeurs par défaut des réglages). J0-J2, J4, J5 faits ; J6 et J7 faits pour l'application d'exemple (image complète vérifiée au pixel, à 420 dpi depuis le 23 octobre) ; J8 fait (fenêtre Win32, clics et touches jusqu'à `View.onClick`, BACK comme Android 12+, prouvés par des tests e2e) ; J9 fait (navigation entre activités, toasts et dialogues prouvés par des e2e) ; J10 fait le 11 décembre (Music n'a plus d'activité de lancement dans Android 17 ; DeskClock passe `Application.onCreate` et `DeskClock.onCreate`, **s'affiche** comme sur un téléphone et **répond aux touchers** : onglet ALARM et liste des alarmes lue dans SQLite, e2e `process-deskclock` et `process-deskclock-alarms` ; une alarme se crée par le sélecteur d'heure et se déplie, e2e `process-deskclock-new-alarm` et `process-deskclock-expand-alarm` ; chronomètre et minuteur tournent, e2e `process-deskclock-stopwatch` et `process-deskclock-timer` ; un minuteur expire : alarme livrée, `TimerService` démarré et sonnerie jouée, e2e `process-deskclock-timer-expired` ; **Calendar** de la GSI (Kotlin) aussi, à un instant fixé par `--wall-clock` : vue semaine (passé grisé, ligne de l'heure), menu Jour/Semaine/Mois vers la vue mois, en-tête d'un jour vers la vue jour, e2e `process-calendar`, `process-calendar-month`, `process-calendar-day`) ; J3 en cours : **fournisseurs des paquets système dans le processus** (11 décembre) : les paquets de l'image sont indexés (`framework_packages.cpp`, manifestes lus seuls), un fournisseur d'un autre paquet (ContactsProvider, CalendarProvider) est créé dans le processus de l'application avec l'`Application` de son paquet (`LoadedApk.makeApplicationInner`), son uid propre (10001 et suivants), son dossier de données (`Vfs::mount_package_data`) et ses permissions ; l'identité Binder (`getCallingUid`, `clearCallingIdentity`) se déduit de la pile Java comme celle d'une transaction ; e2e `process-contacts` (liste vide sur le vrai ContactsProvider) et `process-dialer`. Aussi : adaptateurs de synchronisation et cache de `ContentService`, `getMimeTypeFilterAsync`, `resolveContentProvider`, type MIME dans la résolution des intents, `getUserPropertiesCopy`, `getProfileIds`, `getProfileType`, collation `PHONEBOOK` (et force primaire de `LOCALIZED`), `Debug.getMemInfo`. Le 11 décembre aussi : **DocumentsUI** (e2e `process-documentsui` : DownloadProvider et MediaProvider, paquet d'un APEX, dans le processus ; services `overlay` et `mount`, `getAppTasks`, `FileObserver` sur l'inotify émulé, DRM sans moteur) et **Messaging** (e2e `process-messaging` : TelephonyProvider sous `android.uid.phone`, `telephony.registry` d'un appareil sans téléphonie) ; capteurs absents (`SystemSensorManager`) ; un fournisseur d'un paquet système est créé sur le fil principal de son paquet (un `HandlerThread` par paquet, comme le fil principal de son processus). **Classes par chargeur** (11 décembre) : la table des classes du runtime est indexée par descripteur et chargeur de définition, comme le `ClassLinker` d'ART (amorçage d'abord, puis les classes et les DEX du chargeur, ses parents) ; deux copies de Kotlin, androidx ou Guava (l'application et un paquet système du processus) coexistent ; test unitaire `classes_are_per_loader`. Aussi : états activés des composants pour tous les paquets (MediaProvider active ses services), service `shortcut` réduit, service `statsmanager` sans statsd, `MediaCodec` initialisable, régions de flou acceptées. **Services de la plateforme vérifiés de bout en bout** (11 décembre, e2e `host-platform` : `PlatformProbe` dans le processus de l'échantillon `platform-demo`) : raccourcis, adaptateur de synchronisation déclaré par le manifeste et réglages de synchronisation, cache de contenu, rappel de `StatsManager`, `SubscriptionManager`, overlays de l'image (dont ceux de `/product` désactivés), volumes de stockage, capteurs et DRM absents, `Debug.getMemInfo`, `getType` (`SettingsProvider` comme AOSP), `FileObserver`, identité Binder, collations SQLite, `MediaCodec` sans codec (`IllegalArgumentException` de `native_setup`, NAME_NOT_FOUND), `getAppTasks` jusqu'à `finishAndRemoveTask`. Permissions de `ContentService` (READ/WRITE_SYNC_SETTINGS, READ_SYNC_STATS, CACHE_CONTENT) et de `statsmanager` (REGISTER_STATS_PULL_ATOM) exigées avec les messages d'AOSP (ligne « refus » de `host-services`). `FindClass` depuis une native résout dans le chargeur de l'appelant (test unitaire `jni_find_class_uses_the_caller_loader`) ; `AA_STACKS_AFTER_MS` écrit les piles de tous les fils (e2e `process-stacks`). **Settings** (11 décembre, e2e `process-settings` : son écran d'accueil) : `invoke-virtual` ne choisit plus qu'une méthode qui surcharge vraiment la méthode résolue (une méthode privée ou de paquet d'une sous-classe ne la remplace pas ; test unitaire `invoke_virtual_selects_overrides_only`) ; « ne pas déranger » en lecture seule dans `NotificationService` (configuration par défaut de `ZenModeHelper`, règles automatiques converties). **Parcours d'usage** (12 décembre) : Settings s'exécute sous `android.uid.system`, l'uid de son `sharedUserId` (comme PackageManagerService l'attribue ; `getuid`, `Process.myUid`, l'identité Binder et le propriétaire des fichiers suivent), et ouvre **Affichage** (e2e `process-settings-display`) avec les services `lock_settings` (aucun verrouillage d'écran), `color_display` (sans gestion des couleurs), `device_policy` (appareil sans administrateur), `network_management` (sans netd) et `UserManager.getProfiles` ; le « + » de **Messaging** ouvre la nouvelle conversation (e2e `process-messaging-new`, image décodée par les nouvelles natives de `BitmapFactory` : asset, tableau, flux, descripteur, `inSampleSize`, densité, padding des nine-patch ; PNG d'abord, puis le 23 décembre JPEG, WebP, GIF, BMP, ICO et HEIF par les codecs de Windows (WIC), test unitaire `graphics_platform_codecs_decode_other_formats` ; TIFF et autres formats qu'Android ne lit pas rendent null ; WebP et HEIF dépendent des composants installés : les images Windows Server, celle de la CI comprise, n'ont pas le codec WebP, et une image WebP y rend null) ; **Calendar** : un événement inséré dans le vrai CalendarProvider du processus et relu dans `Instances` (récurrence développée, e2e `process-calendar-event`). Ce Calendar (portage Kotlin d'AOSP 17) n'a pas d'éditeur d'événements et ne peut en dessiner aucun : `EventGeometry.computeEventRect` convertit un `Int` en `Float` (`ClassCastException`, aussi sur un téléphone), et `Event.kt` exige RRULE et RDATE non nuls. Aussi : service `appwidget` sans hôte (fonction `android.software.app_widgets` déclarée), `Color.RGBToHSV`/`HSVToColor` portés de Skia, étape `press X Y MS` des scripts d'entrée (appui long). **Activités d'autres applications** (12 décembre, e2e `process-contacts-default-account`) : une intention implicite est aussi résolue parmi les activités exportées des paquets du système (actions de leurs filtres indexées avec les manifestes) ; l'activité tourne dans le processus avec l'`Application`, l'uid et les données de son paquet (`ActivityService.preparePackage`) : le « + » de Contacts ouvre l'écran « Contacts storage » de Settings, où « Device only » se choisit. `queryIntentServices` aussi. Services ajoutés : `batterystats` (sans historique : statistiques vides, temps restants inconnus), `batteryproperties` (capacité et état de la batterie de l'hôte, le reste NAME_NOT_FOUND), `storagestats` (capacités de `statvfs`, arrondi de `FileUtils.roundStorageSize`, PACKAGE_USAGE_STATS exigé pour un autre uid), `usb` (aucun périphérique ni accessoire), `slice`, `safety_center` (Safety Center désactivé, configuration prévue par AOSP) ; `getBrightnessByUnit` (luminosité affichée 87 % pour 0,5, formule de `DisplayManagerService`), `getVolumes`, et les méthodes que Settings appelait sans implémentation. **Valeurs par défaut des réglages** : celles que `DatabaseHelper` du vrai SettingsProvider écrit à la création (86 entrées) puis celles qu'ajoutent les étapes de mise à niveau d'`UpgradeController` (42 entrées ; pas celles des montres, ni `LOCATION_MODE`, dérivé d'autres réglages), lues dans les ressources du `SettingsProvider.apk` de l'image ; une valeur `@null` (`def_text_show_password` de la GSI) n'en donne aucune, comme le fait AOSP. Vérifié par la ligne « batterie » et « stockage et USB » de `host-platform`. Hors de G3 (le plan de l'ADR-006 n'en prévoit rien) : Gallery2 rend par OpenGL ES (`GLSurfaceView`), un rendu GPU que le plan devra ajouter (le rendu de J7 est logiciel ; voir « Prochaines étapes ») ; la bibliothèque native de MediaProvider (`FuseDaemon`) relève de G4 ; `wifi` est celui d'un téléphone dont le Wi-Fi est éteint (`WifiService`, sonde « Wi-Fi » de `e2e-host-platform`) : ni analyse ni connexion, le réseau reste celui de l'hôte. |
| G4    | Couche native ELF (bibliothèques `.so` des applications)    | 95 %       | **En cours** depuis le 11 décembre. 95 % estimés par l'effort : **images partagées, polices et petites familles du NDK** (≈ 1 %, 28 décembre : `AHardwareBuffer`, `EGLImage`, `AImageReader`, `libjnigraphics` 39 symboles sur 39, `libandroid` 400 sur 459 (443 le 2 janvier, avec `ASurfaceControl` : voir « Les couches d'une application »), méthodes natives à nombre d'arguments quelconque, pile entière ; voir « Bibliothèques natives, suite »), **bibliothèques de la plateforme** (≈ 3 %, 25 au 27 décembre : `libOpenSLES`, `libaaudio`, `libc` (de 676 à 1454 symboles sur 1454), `libdl`, et tout ce que le NDK offre de `liblog` et `libz` ; voir « Son des bibliothèques natives » et « La libc, suite »), J1-J4 (chargeur ELF, ≈ 15 %), J5 (shims bionic, ≈ 10 %), J6-J7 (`System.loadLibrary`, JNI, `.so` de l'APK, ≈ 10 %), J8 (`%fs`, protecteur de pile, TLS ELF, validation sur le vrai `libc++_shared.so` du NDK, ≈ 20 %) et les fils natifs, sockets et `mmap` (≈ 15 % sur 20) sont prouvés ; les signaux le 22 décembre (≈ 2 % : délivrance au fil appelant et, par APC utilisateur spéciale, à un autre fil, attente et masques, actions par défaut, `abort` vers le gestionnaire de `SIGABRT` ; test unitaire `bionic_signals` sur du code compilé pour Android ; **signaux nés des fautes** le 23 décembre (≈ 1 %) : une exception du processeur à une instruction d'une bibliothèque x86_64 chargée devient le signal de Linux quand la bibliothèque a posé un gestionnaire (`SIGSEGV` avec `SEGV_MAPERR` ou `SEGV_ACCERR` et `si_addr`, `SIGBUS`, `SIGFPE`, `SIGILL`, `SIGTRAP`) : `ucontext_t` x86_64 de Linux fait du contexte Windows (registres, état FPU, masque), gestionnaire appelé sur le fil fautif, registres qu'il laisse repris (rediriger `RIP` comme Unity ou Mono), ou sortie par `siglongjmp` ; et `setjmp`, `_setjmp`, `sigsetjmp`, `longjmp`, `siglongjmp` pour le code x86_64, qui n'existaient pas (`setjmp.S`, masque de signaux sauvé et rendu) ; test unitaire `bionic_fault_signals` (`setjmp`/`longjmp` depuis quatre cadres, `SIGSEGV` à l'adresse 0x1230 puis 0x1240 quitté par `siglongjmp`, `SIGILL` dont le gestionnaire avance `RIP` après `ud2` et pose `RAX`, `SIGFPE` d'une division entière par zéro) ; restent les fautes dans le code des shims eux-mêmes, `sigaltstack` (un débordement de pile reste fatal), les minuteries et les signaux d'autres processus) ; **mémoire partagée** le 23 décembre (≈ 1 %) : `android.os.SharedMemory` (`nCreate`, `nGetSize`, `nSetProt`), `memfd_create` et `ASharedMemory_create`, `getSize`, `setProt` de libandroid sur une section Windows (`vfs::shared_memory`) ; `mmap` `MAP_SHARED`, en Java (`Os.mmap`, région de la mémoire native émulée sur la vue) comme en natif, projette la section au lieu d'en copier les octets, depuis un décalage aligné sur les 64 Kio de Windows ; `read` et `write` du descripteur atteignent les mêmes octets ; masque de protection d'ashmem (seulement réduit, projection en écriture refusée ensuite, `EPERM`) ; un descripteur passé à un autre processus y arrive comme la section dupliquée. Prouvé par le test unitaire `bionic_shared_memory` (deux projections d'un `memfd` partagent leurs octets, `pread` les voit, projection à 4 Kio, masque réduit puis écriture refusée) et par l'e2e `host-processes` (un `SharedMemory` écrit par le premier processus, envoyé à l'enfant par une transaction : l'enfant lit « écrit par le parent » dans sa projection et y écrit, le parent lit « écrit par l'enfant » dans la sienne) ; restent `/dev/ashmem` ouvert directement, les sceaux de `memfd`, un `memfd` agrandi après sa première taille, `MAP_FIXED` sur une section, et `CursorWindow` qui voyage encore copiée ; AF_UNIX natif et `SCM_RIGHTS` le même jour (≈ 2 % : les sockets AF_UNIX de la libcore servent aussi le code natif, descripteurs passés entre code natif et Java ; e2e `process-native-lib`, « AF_UNIX : 0 » sur 20 vérifications, `SO_PEERCRED` et `SO_TYPE` compris ; restent `SCM_CREDENTIALS` natif et le passage entre processus, ≈ 1 %) ; restent surtout les `.so` ARM64 par traduction (≈ 25 %, [ADR-013](adr/ADR-013-bibliotheques-arm64.md)), dont le jalon **A1 est fait le 22 décembre** (≈ 2 %) : dynarmic (0BSD, interface A64) et ses dépendances dans `runtime/third_party` (option CMake `AA_ARM64`, activée par la CI Windows), module `runtime/arm64` (un traducteur et une pile d'invité de 8 Mio par fil, mémoire de l'hôte aux mêmes adresses, retour par une sentinelle `SVC`), et le chargeur ELF accepte `EM_AARCH64` quand le traducteur est installé : relocations AArch64 (`RELATIVE`, `ABS64`, `GLOB_DAT`, `JUMP_SLOT`, `IRELATIVE`), pages de code non exécutables pour l'hôte, initialiseurs, finaliseurs et résolveurs IFUNC exécutés par le traducteur. Prouvé par le test unitaire `arm64_runs_aarch64_library` (`libaa_arm64calc.so` compilé par clang pour `aarch64-linux-android26` : constructeur, pointeurs relogés, récursion, appel indirect, huit arguments, division, `UMULH`, lecture et écriture de la mémoire de l'hôte, un second fil, faute de l'invité signalée sans casser le traducteur). **A2 fait le même jour** (≈ 2 %) : les imports du code AArch64 vers les fonctions de l'hôte (shims de bionic, autres bibliothèques x86_64) passent par des trampolines `SVC #1 ; RET` suivis du numéro de l'entrée ; `host_call.S` convertit AAPCS64 vers System V sans connaître la signature (X0-X5 vers les six registres entiers, X6, X7 puis huit mots de la pile de l'invité vers la pile de l'hôte, V0-V7 vers XMM0-7 avec `%al` = 8 pour les fonctions variadiques ; RAX, RDX, XMM0, XMM1 rendus dans X0, X1, V0, V1) ; un `va_list` AAPCS64 des familles `printf` et `scanf` (`vsnprintf`, `__android_log_vprint`, `vsscanf`…) est reconstruit en `va_list` System V d'après le format ; un symbole de données de l'hôte (`environ`, `__sF`) reste à son adresse. Prouvé par le test unitaire `arm64_calls_the_host` (`libaa_arm64imports.so`, dix imports) : `snprintf` à treize arguments dont trois sur la pile et deux doubles, un `va_list` transmis à `vsnprintf` (largeur `*`, `long long`, `%g`), `strlen`, `malloc`/`free`, `errno` à ERANGE par `strtol`, `strtod` rendu en D0, une fonction de l'hôte à sept entiers et trois doubles, `sscanf` ; trois passages. **A3 fait le même jour** (≈ 2 %) : l'hôte appelle des fonctions AArch64 (comparateur de `qsort`, routine de `pthread_create`) comme du code System V ; leurs pages n'étant pas exécutables, la faute d'exécution à l'adresse même de la fonction est reprise par un gestionnaire d'exceptions vectorisé dans une entrée (`aa_arm64_guest_entry`) qui convertit System V vers AAPCS64 et lance le traducteur ; chaque fil a un traducteur par niveau d'imbrication (invité → hôte → invité), l'appel intérieur partant sous la pile des niveaux en cours ; chaque fil a son bloc `TPIDR_EL0` (emplacements TLS de bionic pour arm64, protecteur de pile à `[TPIDR_EL0 + 40]`) ; relocations TLS AArch64 (`TLSDESC` résolu par le traducteur vers les blocs TLS ELF de `elf_tls`, `TLS_DTPMOD`, `TLS_DTPREL`, `TLS_TPREL` refusé comme bionic pour une bibliothèque ouverte par `dlopen`). Prouvé par le test unitaire `arm64_is_called_back_by_the_host` (`libaa_arm64callbacks.so`, API 29, `-fstack-protector-all`) : `qsort` de l'hôte avec le comparateur de l'invité, puis un comparateur qui appelle lui-même `snprintf` et `strcmp`, variables `__thread` locale et globale (deux `TLSDESC`) propres à chaque fil, routine de `pthread_create` exécutée sur un nouveau fil (valeurs initiales du modèle, résultat rendu par `pthread_join`), protecteur de pile ; trois passages. **A4 commencé** (≈ 1 %) : atomiques (moniteur exclusif global de dynarmic, un numéro de processeur par traducteur pris dans une liste libre, `STXR` réalisé par compare-and-swap de l'hôte avec la valeur lue par `LDXR`, 16 octets par `CMPXCHG16B` ; les instructions LSE d'ARMv8.1 que dynarmic ne décode pas, `LD<op>` et `SWP` de toutes tailles, `CAS`, `CASP`, `LDAPR`, émulées dans `InterpreterFallback` par des atomiques de l'hôte) et appels de code de l'hôte par simple pointeur (tables de fonctions comme `JNIEnv`, résultats de `dlsym`) : la lecture d'une instruction dans une page exécutable de l'hôte rend `NoExecuteFault`, changé en appel de l'hôte suivi d'un retour à X30. Prouvé par le test unitaire `arm64_atomics_and_host_pointers` (`libaa_arm64atomics.so`, `-march=armv8-a -mno-outline-atomics`) : quatre fils × 20 000 incréments par `LDAXR`/`STLXR`, `LDADDAL` et `CASAL` sans perte, `LDSMAXAL`, `LDCLRAL`, `SWPAL`, `CASPAL`, une table de fonctions de l'hôte appelée par pointeur (entier et double) ; trois passages. Puis (≈ 1 %) **l'ABI arm64 de bionic** devant les shims x86_64 (`runtime/arm64/guest_abi.cpp`) : `struct stat` de 128 octets (`stat`, `lstat`, `fstat`, `fstatat` et leurs variantes 64), drapeaux `O_DIRECTORY`, `O_NOFOLLOW`, `O_DIRECT`, `O_LARGEFILE` aux valeurs d'arm64 (`open`, `openat`, `__open_2`, `__openat_2`, `fcntl` `F_GETFL`/`F_SETFL`), `epoll_event` de 16 octets (`epoll_ctl`, `epoll_wait`, `epoll_pwait`), numéros de `syscall` d'arm64 (`futex`, `gettid`, `getrandom`), `getauxval` (`AT_HWCAP` du processeur traduit : FP, ASIMD, AES, PMULL, SHA1, SHA2, CRC32, sans LSE ; aussi passé aux résolveurs IFUNC) ; et **l'invalidation des traductions** : un journal des plages de code changées (bibliothèque projetée ou retirée, `IC IVAU`, `IC IALLU`) que chaque traducteur applique avant de s'exécuter et après chaque appel de l'hôte. Prouvé par les tests unitaires `arm64_sees_arm64_structures` (`libaa_arm64abi.so` : taille, type et inode d'un fichier par `stat` et `fstat` avec une sentinelle après les 128 octets, `O_DIRECTORY` sur un dossier et un fichier, `O_NONBLOCK` relu par `F_GETFL`, un tube signalé par `epoll` avec ses 64 bits de données, `syscall(178)` égal à `gettid`, `AT_HWCAP`) et par `rewrite_code` dans `arm64_atomics_and_host_pointers` (code réécrit par l'invité puis `IC IVAU` : 12 attendu, 11 sans invalidation) ; sans le journal, la suite `arm64` plantait déjà quand une bibliothèque était chargée à l'adresse d'une autre déchargée. **A4 atteint le 22 décembre** (≈ 3 % de plus) : **une application dont le code natif n'existe qu'en `lib/arm64-v8a` tourne sur le vrai framework**. Le processus d'application installe le traducteur ; une APK sans `lib/x86_64` voit ses bibliothèques `arm64-v8a` servies à `/data/app/<paquet>/lib/arm64`, `nativeLibraryDir` et `primaryCpuAbi` (`arm64-v8a`) suivent, comme PackageManagerService choisit la première ABI de l'appareil présente dans l'APK ; `ro.product.cpu.abilist` vaut `x86_64,arm64-v8a`, comme un appareil x86_64 avec pont natif ; les fonctions JNI `Call*MethodV`, `CallNonvirtual*MethodV`, `CallStatic*MethodV` et `NewObjectV` atteintes par la table de `JNIEnv` reçoivent leur `va_list` AAPCS64 converti d'après la signature du `jmethodID`. Prouvé par l'e2e `process-native-lib-arm64` (l'échantillon `native-lib` avec seulement son `libnative.so` compilé pour `aarch64-linux-android26` : `JNI_OnLoad` et `RegisterNatives`, `NewDirectByteBuffer` et `CallIntMethodA`, `CallIntMethod` variadique et `CallIntMethodV` sur un `va_list` d'arm64 (`0x12345678` les deux), AF_UNIX « 0 » sur 20 vérifications, fichier écrit et relu, compteur `__thread`, texte « Bonjour du code natif : 42 (arm64-v8a) » vérifié au pixel, la fin du texte n'existant pas dans la version x86_64) ; trois passages, comme `process-native-lib`, qui vérifie aussi les deux formes JNI. **A5 atteint le même jour** (≈ 3 %) : **une vraie application dont le code natif n'existe qu'en ARM, MuPDF viewer** (F-Droid, `com.artifex.mupdf.viewer.app` 1.28.5a ; `libmupdf_java.so` de 10,8 Mio pour arm64-v8a, armeabi-v7a et x86, sans x86_64) **ouvre et affiche un PDF** : le document est lu par la bibliothèque traduite et sa page est dessinée par elle dans un `Bitmap`. Il a fallu : `setjmp`, `sigsetjmp`, `longjmp`, `siglongjmp` en code AArch64 du traducteur (registres de l'invité ; le masque de signaux n'est pas sauvé), **`libjnigraphics`** (`AndroidBitmap_getInfo`, `lockPixels`, `unlockPixels`, comme `frameworks/base/native/graphics/jni/bitmap.cpp` : `Bitmap` ARGB_8888 seulement, les autres configurations étant gardées en 32 bits ; aussi pour le code x86_64), `compress`, `compress2`, `compressBound`, `uncompress` de zlib, `system` (pas de shell : -1, `ENOSYS`), `libstdc++.so` comme bibliothèque du système ; la résolution de l'intention de lancement avec ses données et son type (`ProcessLauncher --type`) et `exec --push` (un fichier posé sur l'appareil avant le démarrage, comme `adb push`). Prouvé par l'e2e `process-mupdf-arm64` (entrée facultative `AA_MUPDF_APK`, `tools/fetch-android-inputs.sh --mupdf` avec son SHA-256 ; `tests/e2e/data/arm64.pdf` ouvert par `ACTION_VIEW` : rectangle bleu `#194CCC`, deux lignes de texte noir et page blanche vérifiés au pixel ; trois passages) et par `jumps` dans `arm64_sees_arm64_structures` (saut depuis cinq cadres, `longjmp(env, 0)` rend 1). **Deux autres applications réelles ARM seulement** le 23 décembre (F-Droid, entrées facultatives `AA_CUTECALC_APK` et `AA_SQUARECHESS_APK`, `tools/fetch-android-inputs.sh --arm64-apps` avec leurs SHA-256) : **Vanilla**, une calculatrice Jetpack Compose (e2e `process-cutecalc-arm64` : 7 × 8 tapé, « 56 » affiché, vérifié au pixel), et **Square Chess**, dont le moteur d'échecs est `libsquarefish.so` en arm64 (e2e `process-squarechess-arm64` : partie contre l'ordinateur avec les noirs, bibliothèque chargée, premier coup du moteur calculé par le code traduit et inscrit dans la liste des coups, vérifié au pixel) ; trois passages chacun. Square Chess a révélé que `PathMeasure` n'avait aucune native (`UnsatisfiedLinkError` à l'animation du dialogue de partie) : ses neuf natives suivent `android_graphics_PathMeasure.cpp` sur `SkPathMeasure` de Skia (étiquette de table 0x1139). **Deux autres jeux ARM seulement** le 23 décembre : **CrossWords** (e2e `process-crosswords-arm64`, entrée `AA_CROSSWORDS_APK` : partie sur un appareil, planche dessinée, premier coup du robot de `libxwjni.so` annoncé ; il a demandé `Bitmap.getColorSpace` et `Bitmap.compress`) et **GoDroid** (e2e `process-godroid-arm64`, entrée `AA_GODROID_APK` : planche JPEG dans un `SurfaceView`, adversaire GnuGo, exécutable arm64 lancé par `ProcessBuilder` et piloté en GTP, pierre noire posée par un toucher et réponse de GnuGo, qui varie d'une partie à l'autre) ; trois passages chacun. **Écarts d'ABI comblés le 23 décembre** (≈ 1 %) : `fenv` de l'invité en code AArch64 du traducteur (port de `libm/fenv-arm64.c` de bionic, `MRS`/`MSR` sur FPCR et FPSR : modes d'arrondi 0 à 3, `FE_DENORMAL` compris, `FE_DFL_ENV`, environnement passé entre niveaux d'imbrication), positions `%n$` et `*n$` des `va_list` de `printf` reconstruits (comme `__find_arguments`, format réécrit sans positions pour les shims), appels système bruts `SVC #0` (numéro dans X8, -errno dans X0 : `openat`, `close`, `read`, `write`, `exit_group`, `futex`, `nanosleep`, `clock_gettime`, `sched_yield`, `getpid`, `gettid`, `getrandom` ; `syscall()` passe par eux), `mallinfo` rendu par X8 (premier argument caché de System V ; tas de l'hôte parcouru). Prouvé par les tests unitaires `arm64_positional_printf_arguments`, `arm64_floating_point_environment` (arrondi vérifié au dernier bit, drapeaux de division par zéro, invalide, inexact, dépassement), `arm64_raw_system_calls` et `arm64_results_in_memory` ; suite `arm64` (9 tests) trois fois. Pas encore : les structures de plus de 16 octets passées par valeur, les HFA, plus de huit arguments flottants, les positions dans `scanf` et dans les appels variadiques directs (`snprintf("%1$d")` : les shims de `printf` n'ont pas les positions), le masque de signaux de `sigsetjmp`, un fil créé par l'invité part avec FPCR à 0, une faute de l'invité dans un rappel termine le processus (comme `SIGSEGV`). **G4-J1 à J4 faits** (`runtime/elf`, [ADR-009](adr/ADR-009-couche-native-elf.md)) : validation ELF-64 x86_64, projection `VirtualAlloc` des `PT_LOAD`, relocations `RELATIVE`, `64`, `GLOB_DAT`, `JUMP_SLOT`, `IRELATIVE` depuis `DT_RELA`, `DT_JMPREL`, les relocations empaquetées d'Android (`APS2`) et `RELR`, protections W^X par page et `PT_GNU_RELRO` en lecture seule, symboles par `DT_GNU_HASH` et `DT_HASH`, `DT_NEEDED` en largeur d'abord puis exports de l'hôte, initialiseurs et finaliseurs ; refus comme bionic (« cannot locate symbol », ARM, fichier tronqué). Prouvé par les tests unitaires `elf_*` sur des bibliothèques compilées par clang et lld pour `x86_64-linux-android26` (`tests/native/elf`, trois dispositions de relocations). **G4-J5 fait** (11 décembre, `runtime/bionic`) : shims `libc`, `libm`, `libdl` et `liblog` en System V (tas, chaînes, FORTIFY, `printf` sur les `va_list` System V et le `long double` binaire128, fichiers et `struct stat` sur le VFS avec les descripteurs de la libcore, `FILE`, `pthread` mutex/cond/once/clés, horloges du runtime, `dlopen`/`dlsym`/`dlerror`, `__android_log_*`), constantes et messages de bionic et liblog à `android-17.0.0_r1` ; un `DT_NEEDED` vers ces quatre bibliothèques est satisfait par les shims. Prouvé par les tests unitaires `bionic_*` (`libaa_bionictest.so`, clang et lld). **G4-J6 et J7 faits** (12 décembre) : les `.so` `lib/x86_64` de l'APK sont servis à `/data/app/<paquet>/lib/x86_64` (le `nativeLibraryDir`), `Runtime.nativeLoad` d'un chemin sous `/data` les charge par le `Linker` sur les shims et appelle `JNI_OnLoad` (contrôles et messages d'ART : `JNI_ERR returned from JNI_OnLoad`, `Bad JNI version`, échec précédent), une méthode `native` sans `RegisterNatives` est liée à son symbole `Java_` (nom court puis long, `MangleForJni`) à son premier appel, sinon `UnsatisfiedLinkError` « No implementation found for … » ; les shims de fichiers et `libdl` reprennent le verrou global (`rt::NativeAccess`), que le code natif n'a pas. Les bibliothèques de la plateforme (`libstats_jni`…) restent servies par le pont. **Prouvé sur le vrai framework** par l'e2e `process-native-lib` (vrai `libnative.so` compilé par clang : `System.loadLibrary`, `JNI_OnLoad` avec `RegisterNatives` et liblog, `Java_…_stringFromJNI` qui formate et écrit puis relit un fichier, texte affiché vérifié au pixel). Simplifié : un seul espace de noms pour le processus, `DT_NEEDED` cherchés dans les dossiers des bibliothèques déjà chargées (pas dans `/system`). **G4-J8 fait** (12 décembre, `runtime/elf/elf_tls.cpp`) : sous Windows x64 la base de `%fs` vaut 0 et ne se règle pas ; une lecture des emplacements de bionic (`%fs:0` SELF, `%fs:0x28` protecteur de pile) fait donc une faute à l'adresse 8×k. Un gestionnaire d'exceptions vectorisé décode l'instruction fautive d'une bibliothèque chargée, vérifie qu'elle adresse `%fs` par un déplacement absolu égal à l'adresse fautive, et la corrige une fois en place, à longueur égale : préfixe `0x64` → `0x65` (`%gs`) et déplacement vers l'emplacement du TEB d'un index `TlsAlloc` (`gs:0x1480 + 8×index`), un par emplacement de bionic, réglé pour chaque fil qui exécute du code natif (initialiseurs, `JNI_OnLoad`, chaque méthode native). SELF pointe vers la zone du fil, le protecteur de pile est une valeur aléatoire du processus. **TLS ELF** du modèle général (à partir de l'API 29) : `PT_TLS` comme module, relocations `R_X86_64_DTPMOD64` et `DTPOFF64`, `__tls_get_addr` exporté par les shims, un bloc par fil et par module (données initialisées puis zéros). Prouvé par les tests unitaires `elf_tls_decodes_fs_accesses` et `elf_tls_slots_stack_protector_and_thread_variables` (`libaa_elftls.so`, clang et lld, `-fstack-protector-all` : `%fs:0`, `%fs:0x28` et la forme `moffs`, sites corrigés une seule fois, variables `__thread` propres à chaque fil) et **sur le vrai framework** par `process-native-lib`, dont le `libnative.so` est désormais compilé comme le fait le NDK (`-fstack-protector-strong`) avec un compteur `__thread` (« appel 1 de ce fil »). Variables TLS d'une autre bibliothèque (test unitaire `elf_tls_variable_of_another_library`) et refus du modèle initial-exec pour une bibliothèque ouverte par `dlopen`, comme bionic, avec son message (« TLS symbol … in dlopened … using IE access model », e2e `native-load-ie`) : toute bibliothèque d'application l'est. Nouvelle commande `anyandroid native load <apk|.so>` (e2e `native-load`). **Validation sur de vrais `.so` du NDK compilés par des tiers** (GmsCore de microG, entrée facultative `AA_MICROG_GMS`) : le `libc++_shared.so` du NDK se charge et ses initialiseurs tournent (e2e `native-load-libcxx`), et les **exceptions C++** traversent une bibliothèque liée à lui (lancée à six cadres de profondeur et attrapée par type, relancée et attrapée par `catch (...)` : e2e `native-cxx-exceptions`, par la vraie libc++abi et son dérouleur, qui trouve les `.eh_frame_hdr` par `dl_iterate_phdr`). Il manquait 84 symboles aux shims, ajoutés comme bionic les implémente : locales (`setlocale`, `newlocale`, `uselocale`, `localeconv`, variantes `*_l` en alias), conversions UTF-8 de `mbrtowc` à `wcsnrtombs`, `wcsto*`, `wmem*`, classes larges (tables Unicode de Windows pour le BMP là où bionic interroge ICU), `strtold` en binaire128, `strftime`, `sscanf`/`vsscanf`, `swprintf`, répertoires (`opendir`, `readdir` avec `.` et `..`), `realpath`, `statvfs`, `pathconf`, `truncate`, `utimensat`, `sendfile`, `ioctl`, `fcntl`, `pthread_rwlock_*`, `pthread_cond_timedwait`, `syscall` (futex, `gettid`, `getrandom`), `sysconf`, `syslog`, `android_set_abort_message`, `dl_iterate_phdr` et le tableau `__sF` d'avant l'API 23 ; test unitaire `bionic_posix_locales_wide_scanf_directories` (`libaa_posixtest.so`, compilé avec protecteur de pile). Restent pour les autres `.so` de GmsCore : conscrypt 12 symboles (sockets, `mmap`, `poll`, `getaddrinfo`), Cronet 73, Mapbox 147 (et EGL/GLES), OpenCV 134 (`libmediandk`, `libjnigraphics`), CameraX 7 (`libandroid`, `libjnigraphics`). **Fils natifs, sockets et `mmap`** (12 décembre) : `pthread_create` (fil Windows avec la zone de fil de bionic, `pthread_t` pointeur vers l'enregistrement du fil comme le `pthread_internal_t*` de bionic, fils joignables et détachés, `pthread_exit`, destructeurs des clés à la fin du fil, attributs, `pthread_getattr_np`, noms) ; `mmap` anonyme et de fichier (privé ; partagé réécrit par `msync`/`munmap`), `munmap` partiel, `mprotect`, `madvise`, `mremap`, les projections exécutables couvertes par le correcteur `%fs` ; sockets AF_INET et AF_INET6 sur Winsock dans la table de descripteurs du VFS (aussi ceux de la libcore, par `vfs::OpenFile::host_socket`), `poll`, `select`, `pipe`/`socketpair` en paires de boucle locale, `getaddrinfo` (`/system/etc/hosts` de l'image puis Windows), `getnameinfo`, `inet_*`, options et délais convertis, permission INTERNET respectée ; conversions Linux ↔ Winsock partagées avec la libcore (`common/linux_net.h`) ; `gmtime_r`, `localtime_r` (fuseau GMT, celui de l'appareil sans `persist.sys.timezone`), `timegm`, `mktime`. Corrigé en route : la lecture des arguments variadiques des shims (`open`, `fcntl`, `ioctl`, `syscall`, `syslog`) pouvait lire des registres jamais sauvés, GCC ne voyant aucun `va_arg`. Prouvé par le test unitaire `bionic_posix_threads_mappings_sockets` (serveur et client TCP sur deux fils, UDP, `poll`, lecture non bloquante `EAGAIN`, `getaddrinfo("localhost")`, projections de fichier relues) et l'e2e `native-load-conscrypt` : le conscrypt de GmsCore (BoringSSL compris) se charge. Restent pour les autres `.so` de GmsCore : CameraX 7 et Mapbox 142 (`libandroid`, `libjnigraphics`, EGL/GLES), OpenCV 125 (`libmediandk`) ; Cronet se charge depuis le 18 décembre (voir G5 : `epoll`, `eventfd`, `timerfd`, `ALooper`, bibliothèques dans un APK). **Exécutables natifs de l'application** (23 décembre, pas encore compté dans le pourcentage) : `ProcessBuilder`/`Runtime.exec` d'un exécutable ELF PIE (x86_64, ou AArch64 traduit) démarre un processus de l'hôte `anyandroid elf-exec` (même VFS : APK, image, `--data-dir`), qui le charge comme `linker64` (dépendances, constructeurs, point d'entrée, `__libc_init` qui appelle `main` puis `exit`) ; entrée, sortie et erreur sont des tubes Windows relayés vers des tubes de la libcore ; `waitFor` (code de sortie, 137 après `destroy`), `redirectErrorStream`, fin d'entrée. Prouvé par les e2e `host-exec` et `host-exec-arm64` (`ExecProbe`, `exec_echo` x86_64 et arm64, 3 fois chacun) ; GoDroid démarre son moteur GnuGo (`libgnugo.so` arm64) et lui parle en GTP (plus de « Could not start the engine ») : deux touchers en E5 jouent `play black E5`, le moteur répond `genmove white` → C3, les deux pierres s'affichent (vérifié à la main, pas encore d'e2e GoDroid). Restent refusés (EACCES) les programmes du système (`/system/bin/sh`…) et les noms cherchés dans PATH ; non reproduit : le refus W^X d'Android 10+ pour un exécutable des données de l'application (seul le répertoire lib est exécutable sur un téléphone), les droits d'exécution (`chmod`), les signaux autres que SIGKILL. Pas encore : signaux (rien n'est délivré ; `pthread_kill` ne vérifie que l'existence du fil), AF_UNIX et AF_NETLINK natifs (EAFNOSUPPORT), données annexes (`SCM_RIGHTS`), une projection partagée ne voit pas les écritures faites ensuite par un descripteur. Pas encore : un accès `%fs` par registre ou à un déplacement négatif (signalés, la faute reste fatale ; seul le modèle initial-exec en produit, refusé ci-dessus), les écritures dans un emplacement (vont au TEB seulement). Manquent aussi : `pthread_create`, signaux, sockets, `mmap`, locale, `scanf`, `.so` ARM |
| G5    | Services Google : microG, puis GApps                        | 77 %       | **En cours**. 77 % estimés par l'effort : **désinstaller, « Ouvrir avec » et Windows Hello** (≈ 1 %, 2 janvier : `PackageInstaller.uninstall` et le dialogue de l'image, le choix entre plusieurs applications, `BiometricPrompt` et les clés qui exigent la personne ; e2e `process-uninstall*`, `process-open-with*`, `process-job-uids`, `process-hello*`, sur des réponses simulées : la vraie invite de Windows Hello n'a jamais été ouverte), **la feuille de partage** (moins de 1 %, le pourcentage n'en change pas, 2 janvier : `IntentResolver` de l'image ; e2e `process-share*`), **l'impression et la reconnaissance de la parole** (≈ 1 %, 2 janvier : `PrintManager`, page web comprise, et `SpeechRecognizer` ; e2e `process-print*`, `process-webview-print`, `process-recognition*`, sur des imprimantes et des reconnaisseurs simulés ; aucune feuille n'est encore sortie d'une vraie imprimante, aucun vrai micro n'a servi), **la synthèse vocale** (moins de 1 %, le pourcentage n'en change pas, 2 janvier : `TextToSpeech` par les voix de Windows ; e2e `process-speech*`, sur des voix simulées ; personne n'a encore écouté les vraies), **`/proc` et `/sys`** (≈ 1 %, 2 janvier : processeurs, mémoire, le processus, ses fils, ses plages et ses descripteurs, en Java et en natif, refus de SELinux compris ; e2e `process-proc`, `process-native-proc` et sa version arm64), **les capteurs et un appareil sans vibreur** (≈ 1 %, 1er janvier : `SensorManager`, `ASensorManager`, sur une source simulée ; les vrais capteurs ne sont pas vérifiés ; e2e `process-sensors*`, `process-native-sensors*`, `process-vibrator*`), **la caméra** (≈ 1 %, 29 décembre : `Camera2`, l'ancienne `Camera`, `VideoSource.CAMERA`, `libcamera2ndk`, sur une source simulée ; la vraie webcam n'est pas vérifiée ; 17 e2e `process-camera-*` et 2 `process-native-camera`), **l'AMR** (moins de 1 %, le pourcentage n'en change pas, 29 décembre : `MediaRecorder` avec ses réglages par défaut, fichiers `.amr`, décodage NB et WB), **les encodeurs et `MediaRecorder`** (≈ 1 %, 29 décembre : AAC LC, H.264 et HEVC pour `MediaCodec` et `AMediaCodec`, surface d'entrée, enregistrement du son et d'une surface ; e2e `host-media-encoder*`, `process-native-encode*`, `process-media-recorder*` ; ni AMR, ni caméra, et le vrai micro n'a pas été essayé), **la position** (≈ 1 %, 29 décembre : `LocationManager` avec ses fournisseurs, ses permissions précise, approchée et d'arrière-plan, `navigator.geolocation`, `FusedLocationProvider` du vrai GmsCore, Réglages > Position ; e2e `process-location*`, `process-webview-location`, `process-gms-location`, `process-settings-location` ; la vraie position du PC n'a pas été essayée), **le microphone et les opérations des permissions** (≈ 1 %, 28 décembre : `AudioRecord`, AAudio et OpenSL ES, politique d'enregistrement, mode d'une opération d'après la permission et le premier plan ; e2e `process-record`, `process-native-record`, `-arm64`, `process-app-ops` ; le vrai micro du PC n'a pas été essayé), **les vidéos VP8, VP9, AV1, HEVC, MPEG-4 et H.263** (≈ 1 %, 28 décembre, bibliothèques d'AOSP ; e2e `host-media-video`, `process-video-codecs`, `process-video-view-*`), **identités partagées, volumes et barres du système** (≈ 1 %, 28 décembre : `android:sharedUserId`, volumes et mode de sonnerie appliqués au son, barres masquées et remontrées ; e2e `process-shared-user`, `process-volume`, `process-volume-restart`, `process-loudness`, `process-system-bars`, `-hidden`, `-none` ; voir « Paquets d'une même identité »), **le réseau du PC suivi par les applications** (≈ 1 %, 28 décembre : adresses, routes et DNS de Windows, perte et retour annoncés, page de connexion, tâches arrêtées ; e2e `process-connectivity` et `process-job-network` ; une vraie coupure n'a pas été essayée ; voir « Le réseau du PC »), **Message Cloud Messaging reçu par une application** (≈ 5 %, 28 décembre, à la main avec le propriétaire et son projet Firebase ; critère de sortie de G5 dans l'ADR-002 ; voir « Un message Cloud Messaging reçu » plus bas), **Google Maps et YouTube** (≈ 4 %, 28 décembre, à la main, sans compte : carte, recherche et fiche d'un lieu ; recherche et lecture d'une vidéo ; voir « Google Maps et YouTube »), **les services que ces applications demandent** (≈ 2 %, 28 décembre : sessions multimédias, routes et lecteurs audio, octrois d'URI, notifications déléguées, signatures comparées… ; treize e2e, voir « Services ajoutés le 28 décembre »), **Applications installées par le vrai Play Store** (≈ 3 %, 27 décembre, à la main avec le propriétaire et son compte, comme la connexion du 22 : Gemini et Google Tasks téléchargées et installées par le magasin, Tasks s'affiche, Gmail montre les messages du compte ; les briques sont prouvées par les e2e `process-install`, `process-install-splits`, `process-install-signatures` ; voir « Des applications installées depuis le Play Store » plus bas ; non comptés : Gemini, dont aucune réponse n'est encore vérifiée, mise à jour et désinstallation), **Installation d'applications à l'exécution** (≈ 2 %, 23 décembre ; ce qu'il faut au Play Store pour installer) : `PackageInstallerService` gère des sessions comme PackageInstallerSession d'Android 17 (création, `openWrite` vers `/data/app/vmdl<id>.tmp`, `commit`, `abandon`, `getSessionInfo`, `getMySessions`, accès réservé à l'uid propriétaire avec le message d'AOSP) ; le commit analyse l'APK et l'installe en `/data/app/<paquet>-1/base.apk`, en lecture seule (ART refuse le code d'un fichier modifiable : « Writable dex file … is not allowed », vu au premier essai), rend le statut au `PendingIntent` de l'installateur avec les extras de `sendOnPackageInstalled` (`STATUS_SUCCESS`, « INSTALL_SUCCEEDED », paquet, session) et diffuse `PACKAGE_ADDED` ; un installateur sans `INSTALL_PACKAGES` reçoit `STATUS_PENDING_USER_ACTION` et l'intention `CONFIRM_INSTALL`, l'installation attendant `setPermissionsResult`. Les paquets installés suivent ceux de l'image dans l'index de `PackageService` (`/data/app/packages.list`, uid stables d'un lancement à l'autre ; `/data/app` est désormais commun à tous les processus) et leur processus démarre avec leur APK de `/data` (`exec data:`). `fw.revocable_fd` vaut `true` : `PackageInstaller.Session` écrit alors dans le descripteur rendu au lieu de passer par la socket de `FileBridge`, que les processus de cet appareil ne se transmettent pas. Prouvé par l'e2e `process-install` (l'échantillon `installer-demo` installe `basic-activity`, posé dans `/sdcard`, par l'API publique de `PackageInstaller` depuis son processus (`InstallProbe`) : session, écriture, validation, statut reçu par son récepteur, `getPackageInfo` du nouveau paquet (uid 10127, pas système, `/data/app/com.anyandroid.samples.basic-1/base.apk`), lancement : `basic-activity` tourne dans son propre processus Windows jusqu'au premier plan ; trois passages). Pas encore : sessions à plusieurs paquets ou différées, APK fractionnés (une APK par session), mise à jour d'un paquet de l'image, comparaison des signatures à la mise à jour, désinstallation, rappels de progression ; le chemin `CONFIRM_INSTALL` (application PackageInstaller de l'image) n'est pas essayé. **Le vrai Play Store connecté à un compte Google** (≈ 3 %, 22 décembre, M3 de l'[ADR-012](adr/ADR-012-plusieurs-applications.md), fait à la main par le propriétaire du dépôt avec son compte, dans une fenêtre, données gardées dans un dossier à part) : « Sign in » mène à la page de Google, Google accepte la connexion, GmsCore échange le code contre un jeton, enregistre le compte `com.google` (`addAccountExplicitlyWithVisibility`), montre son écran « Google services », et le Play Store passe de son écran sans compte (`UnauthenticatedMainActivity`) à son écran principal (`AssetBrowserActivity`). Il a fallu corriger `AccountService` : il prenait tout appelant pour l'application lancée (reste du temps d'un seul processus) et refusait à GmsCore, uid 10093, d'ajouter un compte du type que son authentificateur gère (« cannot explicitly add accounts of type: com.google ») ; le paquet d'un uid est désormais celui que nomme PackageManager, et un authentificateur appartient à l'appelant quand son paquet tourne sous son uid (AOSP compare les signatures des deux uid, pas fait ici). Pas encore de test automatique (il faudrait un compte et Google) ; reste à parcourir le catalogue, télécharger et installer. Avant : **Service `rollback`** (22 décembre) : le Play Store s'arrêtait parfois par « Android is missing rollback service » (`UnsupportedOperationException` sur son fil principal, processus relancé, e2e `process-playstore-add-account` en échec une fois sur deux) ; `RollbackService` répond comme `RollbackManagerServiceImpl` d'un appareil sans retour arrière possible (listes vides, `commitRollback` rend `STATUS_FAILURE_ROLLBACK_UNAVAILABLE` « Rollback unavailable » à son récepteur, vérifications `MANAGE_ROLLBACKS`/`TEST_MANAGE_ROLLBACKS` et appels réservés au système avec les messages d'AOSP, signature d'Android 17 de `snapshotAndRestoreUserData`) ; `host-services` : « toutes reconnues ». **« Sign in » du vrai Play Store mène à la page de connexion de Google dans les processus de GmsCore** (≈ 5 %, 22 décembre, M2 de l'[ADR-012](adr/ADR-012-plusieurs-applications.md), détaillé plus bas : fenêtres, entrées et activités dans les processus de leur application ou de leur paquet, `system_server` séparé sur option ; e2e `process-bind`, `process-bind-touch`, `process-bind-activity`, `process-bind-activity-back`, `process-bind-system-server`, `process-bind-self-restart`, `process-playstore-add-account`, chacun lancé trois fois) ; **le vrai Play Store affiche « Sign in »** (≈ 4 %, 19 décembre, P5 de l'[ADR-011](adr/ADR-011-processus-multiples.md) : Phonesky en quatre processus Windows, principal, `:instant_app_installer`, `:background`, `:quick_launch`, montre son écran « Google Play — Sign in » sans compte, `UnauthenticatedMainActivity` ; e2e `process-playstore-sign-in` avec sondes de pixels, logo aux quatre couleurs et bouton « Sign in », lancé trois fois ; reste à l'utiliser : toucher « Sign in » ne fait rien encore, le Play Store attend GmsCore lancé à côté de lui comme sur un téléphone, « Phenotype.API is not available on this device », et l'authentificateur `com.google` de GmsCore pour `addAccount` : faire tourner deux applications ensemble est l'étape suivante) ; **GmsCore tourne à côté du Play Store** (non compté à part : 20 décembre, [ADR-012](adr/ADR-012-plusieurs-applications.md) M1, les services d'un autre paquet de l'image tournent dans ses propres processus Windows, démarrés avec son APK lu dans l'image et son uid, et ses fournisseurs et récepteurs explicites quand il tourne déjà ; le Play Store lie les services de GmsCore, plus de « Phenotype.API is not available », e2e `process-playstore-gmscore` ; en route : fichiers passés par poignée Windows dupliquée, `System.exit` d'un fil quelconque qui finit le processus, processus mort au démarrage relancé, services relancés, authentificateurs de tous les paquets, `<uses-library>` et ABI des paquets de l'image ; GmsCore répond à l'`addAccount` du Play Store par l'intention de son écran d'ajout de compte, dont l'affichage attend M2, les activités dans un autre processus ; M2a et M2b faits le 22 décembre : les fenêtres d'un processus enfant sont composées à l'écran par le premier processus (couches, transactions et images envoyées par le canal, `SurfaceControl` et `Transaction` dans les `Parcel` ; e2e `process-bind`, fenêtre verte ajoutée par le service `:remote` sondée au pixel) et reçoivent les entrées du répartiteur du premier processus, la fin de chaque événement lui revenant (e2e `process-bind-touch` : un appui sur cette fenêtre déclenche son écouteur dans `:remote`, qui la peint en bleu, sondé, et l'appui est rapporté « traité ») ; M2c fait le même jour : une activité est lancée dans le processus de son `android:process` (e2e `process-bind-activity`, `RemoteActivity` de `:remote` affichée et touchée là-bas, `process-bind-activity-back`, BACK la termine) ; dans le vrai GmsCore, `GoogleSettingsActivity` et le parcours d'ajout de compte jusqu'à `PreAddAccountActivity` tournent maintenant dans `com.google.android.gms.ui` comme sur un téléphone (`process-gmscore-settings`, `process-gmscore-add-account`, `net-gmscore-fcm` lisant l'écran de diagnostic dans ce processus) ; M2e fait aussi, sur option `exec --system-server` : le premier processus n'est que `system_server`, le processus principal de l'application un enfant relancé s'il meurt, ses activités recréées dans le nouveau (e2e `process-bind-system-server`, `process-bind-self-restart` sondé, et `process-gmscore-add-account` en `--system-server` revenu à CODE 0, alors qu'avec M2c seul GmsCore, premier processus, se relançait et terminait l'exécution : 0 réussite sur 3) ; M2d fait le même jour : les activités d'un autre paquet tournent dans les processus de ce paquet ; **« Sign in » du vrai Play Store ouvre le parcours d'ajout de compte de GmsCore dans les processus de GmsCore** (e2e `process-playstore-add-account` jusqu'à `PreAddAccountActivity`, en `--system-server`) et, vu à la main, **jusqu'à la page de connexion de Google** (`MinuteMaidActivity`, « Email or phone ») sans mort de processus ; `system_server` séparé **par défaut** depuis le même jour (sondes, `--until-resumed` et `--wall-clock` passés au processus de l'application ; `--app-in-system-server` garde l'ancien mode, utilisé par les deux tests du résumé audio) ; reste M3 (le Play Store connecté à un compte) et M1 bis ; M1 bis fait le 22 décembre : processus identifiés par nom et uid, tous les fournisseurs des autres paquets dans leurs processus, MediaProvider (module APEX) compris, dans son processus comme sur un téléphone (imports de ses bibliothèques, attributs étendus `user.*`, `Class.getFields` avec les champs des interfaces ; test unitaire `bionic_media_provider_imports`, e2e DeskClock et `process-sound`) ; récepteurs déclarés des autres paquets livrés dans leur processus, le même jour (e2e `process-bind-other-receiver` : DeskClock démarré pour une diffusion explicite ; les diffusions implicites exemptées comme `BOOT_COMPLETED` ne vont qu'à l'application lancée) ; coût noté : un processus MediaProvider met ≈ 20 s à démarrer et à créer sa base (plus sous un `ctest -j6` chargé), d'où les attentes ajoutées aux tests DeskClock et `process-sound` (un téléphone le démarre au boot) ; limite levée par M2e, sauf avec `--app-in-system-server` : le premier processus y est aussi `system_server`, une application qui se relance, comme le Play Store quand les modules de GmsCore sont prêts, termine donc toute l'exécution) ; **Cloud Messaging du vrai GmsCore connecté** (≈ 3 %, 18 décembre : checkin de l'appareil réussi auprès de Google (`android.server.checkin.CHECKIN_NOW`, `android_id` dans les Gservices de GSF), enregistrements GCM de GmsCore acceptés (« Got GMS registration »), connexion MCS établie à `mtalk.google.com:5228`, lue sur l'écran « FCM Diagnostics » de GmsCore : « Server: Connected » ; e2e facultatif `net-gmscore-fcm` (`AA_NETWORK_TESTS`), six réussites sur huit avant la correction ci-dessous (un échec pendant une coupure du Wi-Fi, un où l'écran disait « No service » : service GCM pas démarré en 60 s), trois sur trois après ; il a fallu les diffusions `LOCKED_BOOT_COMPLETED`/`BOOT_COMPLETED`, les `<allow-implicit-broadcast>` de `SystemConfig` et l'exemption des permissions de signature, GmsCore traité en mise à jour de son paquet système, les certificats collectés sans course (GmsCore se refusait lui-même : e2e `process-gmscore-signatures`), `NetworkUtils.bindSocketToNetworkHandle`, `TCP_USER_TIMEOUT`, et les services d'Android 17 sans lesquels GmsCore plantait et se tuait (`app_function`, `auth`, `statusbar`, `media_session`, `advanced_protection`, `domain_verification`, l'installateur de paquets, `SET_ALL_config`, `getComponentEnabledSetting` d'une classe inconnue, `Camera.getNumberOfCameras`, `Parcel` au-delà de 64 Mo ; e2e `host-services` : 724 méthodes dans 67 classes, toutes reconnues) ; un message reçu par une application : 28 décembre, voir plus haut ; le plantage du module People de GmsCore (« G3AttributionInfo … does not match the generated schema ») venait du service `app_search` : il ne rendait pas la visibilité des types, GmsCore réécrivait alors sa requête une seconde fois et la refusait ; corrigé, e2e `process-gmscore-people-schema`) ; **Play Store commencé** (18 décembre, le vrai Phonesky crée son `Application` et reprend `AssetBrowserActivity` grâce au service `restrictions` et à `HardwareRendererObserver`, e2e `process-playstore-launch` ; il démarre ensuite des services de ses autres processus (`android:process=":instant_app_installer"`, `:background`) ; dans l'unique processus d'avant, l'`Application` du processus principal ne leur convenait pas (`ClassCastException`) ; depuis le 19 décembre, avec les processus séparés par défaut, ils tournent chacun dans leur processus Windows et le Play Store va jusqu'à `UnauthenticatedMainActivity`, e2e `process-playstore-launch` passé de CODE ANY à CODE 0) ; **processus multiples** ([ADR-011](adr/ADR-011-processus-multiples.md), en cours : un `android:process` sera un processus Windows ; faits le 18 décembre P1 et P2 : un processus enfant démarre son propre runtime et se relie au premier par un canal nommé en ≈ 0,5 s, les transactions Binder passent entre eux (`BinderProxy`, binders dans les `Parcel`, identité de l'appelant, `servicemanager` du parent, `IPackageManager` appelé depuis l'enfant, rappel imbriqué sur le fil qui attend, `oneway` dans l'ordre, `linkToDeath`), e2e `host-processes` ; P3 fait le 19 décembre avec l'option `exec --processes` : `ActivityService` démarre le processus d'un service ou d'un fournisseur de l'application à la demande, le lie par `bindApplication` avec son nom de processus, y envoie ses services et attend la publication de ses fournisseurs ; descripteurs dans les `Parcel` et mémoire partagée d'`ApplicationSharedMemory` en mapping Windows nommé, partagée entre processus ; e2e `process-bind` avec `--processes` (« processus attaché : …:remote (un autre processus Windows : true) », service servi par le fil principal de son propre processus). Avec `--processes`, GmsCore tourne en quatre processus (principal, `.persistent`, `.ui`, `.unstable`) et le Play Store démarre `:instant_app_installer` sans le `ClassCastException` ; P4 en grande partie fait le 19 décembre : diffusions vers les récepteurs enregistrés ou déclarés d'un autre processus et résultat rendu à l'émetteur, `CursorWindow` dans les `Parcel` (format de `writeToParcel`, fenêtre reçue en lecture seule), fichiers ordinaires du bac à sable dans les `Parcel` (rouverts par chemin, drapeaux et position), service `webviewupdate` (`WebViewUpdateServiceImpl2` : fournisseur de `config_webview_packages`), fournisseurs `AndroidKeyStore` dans chaque enfant, identité de l'expéditeur gardée à travers les binders locaux et remise à neuf à chaque transaction reçue (un fil du pool gardait l'identité rendue par `restoreCallingIdentity` : refus aléatoire d'`ACCOUNT_MANAGER`), `futex` `FUTEX_WAIT_BITSET` pour l'abseil de GmsCore (abort sinon) ; e2e `process-bind` (récepteur enregistré puis déclaré de « :remote », curseur et fichier venus de « :remote »), `process-bind-webview`, et **`process-gmscore-add-account-processes` : le parcours d'ajout de compte du vrai GmsCore en quatre processus Windows jusqu'à `PreAddAccountActivity`** (vu à la main jusqu'à `MinuteMaidActivity`, la page de connexion de Google) ; P4 terminé le 19 décembre avec les tubes et les sockets dans les `Parcel` (socket Winsock dupliquée pour le processus destinataire, `WSADuplicateSocketW` : les deux la partagent), les verrous SQLite et la mémoire WAL partagés entre processus (table des verrous et régions `-shm` en mappings nommés, verrous d'un processus terminé libérés ; e2e `host-processes` : 200 lignes écrites en même temps par chaque processus et lues des deux côtés, écriture de l'enfant refusée avec `SQLiteDatabaseLockedException` pendant la transaction exclusive du parent, alors qu'elle passait avant) et le délai de livraison des diffusions (`BROADCAST_FG_TIMEOUT`/`BG_TIMEOUT`, récepteur dont le processus ne démarre pas sauté, `finishReceiver` tardif ignoré ; e2e `process-bind` : « diffusion lente : départ ») ; écarts déclarés : l'ANR n'est que journalisé (Android tue le processus), une fenêtre `CursorWindow` de plus de 16 Kio voyage copiée faute d'ashmem général (`android.os.SharedMemory` absent), l'état AF_UNIX d'une socket (nom, `SCM_RIGHTS` en attente) ne voyage pas ; **processus séparés par défaut depuis le 19 décembre** (`exec --single-process` garde l'ancien mode, couvert par l'e2e `process-gmscore-add-account-single-process`), avec le service `permission_checker` (`PermissionCheckerService` : un fournisseur d'un autre uid vérifie la permission de son appelant ; sans lui, `net-gmscore-fcm` échouait), les enfants en priorité inférieure (groupe d'arrière-plan d'Android ; sans elle, la poignée de main QUIC de Cronet dépassait ses 4 s) et `PROCESSORS` déclaré pour les tests à plusieurs processus ; `ctest -j6` complet : 119 sur 120, le seul échec étant l'aléa « No service » de `net-gmscore-fcm` déjà noté, vert relancé seul ; reste P5 (le Play Store jusqu'à « Sign in », avec sondes de pixels)) ; **Cronet natif dans le vrai GmsCore** (≈ 5 %, 18 décembre : le Cronet de Chromium 149 du module Chimera `CronetDynamite` de GmsCore, chargé dans l'APK du module, `CronetDynamite.apk!/lib/x86_64/…`, au lieu du repli sur Cronet en Java ; e2e `process-gmscore-cronet` : moteur `CronetUrlRequestContext` de `getRealCronetEngine`, requête GET vers un serveur de la boucle locale, réponse 200 et corps lus, lancé trois fois ; Cronet y crée 3 `eventfd`, 1 `timerfd`, 2 `epoll` et 2 `ALooper_addFd`, vérifié par une trace ; shims `epoll`, `eventfd`, `timerfd`, `ALooper` sur les `MessageQueue` Java, `sigaction` gardé sans délivrance, conditions sur `CLOCK_MONOTONIC`, `fnmatch`, `_ctype_`, `getifaddrs`, fdsan et `android_res_nquery` (-ENOSYS) : test unitaire `bionic_events_timers_cronet_imports` ; le Cronet 102 de microG se charge aussi, e2e `native-load-cronet`, mais microG ne livre pas l'API Cronet, que ses clients apportent ; sur le vrai réseau, le même moteur parle aux serveurs de Google : `https://www.google.com/generate_204` répond 204 en HTTP/2 sur TLS (BoringSSL de Chromium, noms par le résolveur système), puis en **HTTP/3 sur QUIC** (UDP) une fois appris par `alt-svc`, poignée de main QUIC faite, une quinzaine de paquets QUIC dans chaque sens, d'après le NetLog de Cronet : e2e facultatif `net-gmscore-cronet-quic` (`AA_NETWORK_TESTS=ON`, Internet requis), lancé trois fois ; il a fallu `IP_MTU_DISCOVER` (valeurs traduites vers celles de Windows) et `IP_RECVTOS` sur la socket UDP, refusés avant (ERR_NOT_IMPLEMENTED, QUIC marqué cassé) ; les connexions IPv6 de Chromium échouent avec ADDRESS_UNREACHABLE comme sous Windows sur cette machine, sans route IPv6 par défaut ; un `exec` finit par `ExitProcess` dès ses rapports écrits, comme `exit_group` : détruire le runtime pendant que les fils de Cronet tournaient faisait planter la fin du processus, d'où un échec de `process-gmscore-settings` sous charge ; depuis, trois `ctest -j6` complets à 112/112) ; **le vrai GmsCore de Google affiche « Google services »** (≈ 5 %, 14 décembre, entrées facultatives `AA_GMS_CORE`, `PrebuiltGmsCore.apk` d'une image GMS, et `AA_GMS_SYSTEM_IMAGE`, cette image : e2e `process-gmscore-settings`, ouvert comme l'entrée « Google » des Réglages par `--action`, il charge ses recommandations et montre, sans compte, la carte « Sign in » ; il a fallu l'index des APEX par manifeste (démarrage de plus de 4 min ramené à 18 s), les bibliothèques partagées de l'image (`<uses-library>` : `org.apache.http.legacy`…), le service `trust`, `getUsers`, l'enregistrement des listes d'affichage (`RecordingCanvas`, `RenderNode` rejoués en `SkPicture`), `environ`, `exit`, `prctl` et `libz.so` pour ses `.so` ; superpositions RRO de l'image non appliquées ; le 14 décembre ensuite, « Sign in » ouvre le vrai parcours d'ajout de compte de Google, e2e `process-gmscore-add-account` jusqu'à `PreAddAccountActivity`, puis, vérifié à la main avec le réseau et WebView2, le checkin de l'appareil réussit auprès des serveurs de Google et **la vraie page de connexion Google de GmsCore s'affiche** (`MinuteMaidActivity` ; au premier essai le checkin dépasse les 10 s que GmsCore lui laisse, le second passe) : sessions d'authentificateur par fonctions, appelant d'une activité, `Parcel.appendFrom` avec binders, `NewDirectByteBuffer`, identité de l'appelant portée par les transactions vers un autre processus, fournisseurs des autres processus de l'application, services `supervision`, `device_identifiers`, `grammatical_inflection`, `getServices`, `getRunningAppProcesses`, Looper principal propre à chaque paquet système hébergé, `__progname` pour DroidGuard ; puis, vérifié à la main, **l'utilisateur se connecte à son compte Google dans le vrai GmsCore**, compte créé par `addAccountExplicitly` ; ensuite ses connexions HTTPS fonctionnent malgré Google Photos hébergé dont l'`Application` changeait les réglages SSL du processus entier, ignorés pour le code d'un autre paquet ; verrous `fcntl` de LevelDB, `ParcelFileDescriptor.dup`, propriétés système des `.so` (tests unitaires bionic), installations, état thermique et une vingtaine de méthodes de services (e2e `host-probe`, `host-services` : 651 méthodes) ; **AndroidKeyStore fonctionne** (≈ 5 %, 14 décembre) : service keystore2 et KeyMint logiciel sur conscrypt, fournisseur installé comme par le zygote, e2e `host-keystore` (AES-GCM et CBC, HMAC, ECDSA, ECDH, RSA OAEP et PKCS#1, KeyInfo, refus d'attestation et de StrongBox, alias, entrées de certificat), GmsCore y génère et utilise sa clé ; service `app_search` (e2e `host-appsearch` : schémas, documents, recherche par mots classée et paginée, suppressions, refus d'un paquet usurpé ; GmsCore y pose son schéma et ses documents sans erreur) ; service `netpolicy` (économiseur de données désactivé, règles des uid, refus d'Android 17 sans `MANAGE_NETWORK_POLICY` ni `OBSERVE_NETWORK_POLICY`) et `getPossibleDisplayInfo` du service `window` (un seul écran), e2e `host-platform` ; activé depuis Settings (uid système) : l'écran « Data Saver » lit l'état et les uid autorisés, son interrupteur appelle `setRestrictBackground` et se relit allumé, e2e `process-settings-data-saver` lancé trois fois ; il a fallu `getInstalledModules` et `getModuleInfo` (port de `ModuleInfoProvider` : métadonnées de `com.android.modulemetadata`, vides dans l'image AOSP), dont le `null` faisait lever une `NullPointerException` à la liste d'applications de Settings ; reste Cronet natif), l'infrastructure des comptes et des services de Google est prouvée sur le vrai framework (≈ 5 %), **microG s'affiche** (≈ 5 %), **la `WebView` existe** (≈ 5 %) et **la connexion à un compte Google aboutit** (≈ 5 %, 13 décembre : vérifiée à la main, identifiants et réseau requis ; ses briques prouvées par e2e : `process-webview-input`, `process-bind` service d'un autre processus, `host-platform` réseau, signatures, configuration de l'appareil et EGL, `process-microg-switch` ; microG crée le compte par `addAccountExplicitly`, jetons et données enregistrés). Détail de la WebView (≈ 5 %, 12 décembre, [ADR-010](adr/ADR-010-webview-sur-webview2.md) : fournisseur de WebView d'AnyAndroid sur WebView2 de Windows, entrée facultative `AA_WEBVIEW2_LOADER` ; e2e `process-webview-page`, Browser2 d'AOSP affiche une page locale dont le script a tourné, `process-webview-input`, toucher, texte, touche DEL et clic dans la page, `console.log` rapporté, et `process-microg-login`, la `LoginActivity` de microG crée sa WebView et s'affiche). Le service `connectivity` déclare depuis le 12 décembre un réseau Ethernet connecté (e2e `host-platform` : `getActiveNetworkInfo`, capacités, `registerDefaultNetworkCallback`) : « Sign in » de microG affiche alors **la vraie page de connexion de Google** dans la WebView (vérifié à la main, réseau et Google requis). Restent : la connexion elle-même (identifiants saisis par l'utilisateur), la création du compte par microG ; les débuts de microG (12 décembre, entrée facultative `AA_MICROG_GMS` : e2e `process-microg-settings`, « microG Settings » de GmsCore, et `process-microg-accounts`, « Google Accounts » qui interroge le service `account` : aucun compte, « Add Google account ») ; restent la connexion à un compte Google (réseau du modèle, page de Google, création du compte), la messagerie Cloud, puis les GApps. Le service `account` (port réduit d'AccountManagerService, e2e `host-services`) est en place ; microG GmsCore affiche ses réglages et sa section **Google Accounts** (« None », authentificateurs `com.google` et `com.google.work` découverts) et Play Store de microG passe `WorkAppsActivity`, vérifiés à la main le 9 décembre (voir « microG » plus bas). **Services liés** (`bindService`, e2e `process-bind`) et **sessions d'authentificateur** (`getAuthToken`, `removeAccount`… sur un authentificateur réel, e2e `process-accounts`) faits. Services `appops`, `connectivity`, `jobscheduler`, `location`, `deviceidle` en place (e2e `host-services`) et fournisseurs de l'application installés dans son processus (réglages de microG). Self-Check complet (`getPermissionInfo` avec les libellés de la plateforme, services `legacy_permission`, `crossprofileapps`, `uimode`). Bloquant : réseau connu du service `connectivity` (connexion) ; `netstats` et l'exécution des tâches faits le 10 décembre (e2e `host-netstats`, `process-jobs`) |
| **Total** | **Android natif sur Windows**                          | **≈ 94 %** | Pondéré par l'effort : G0 5 %, G1 10 %, G2 10 %, G3 30 %, G4 25 %, G5 20 % |

```
G0 ██████████ 100 %
G1 ██████████ 100 %
G2 ██████████ 100 %
G3 ██████████ 100 %
G4 █████████▌  95 %
G5 ███████▋░░  77 %
   ───────────────
   █████████▍ ≈ 94 % vers « Android natif sur Windows »
```

## Ce qui marche aujourd'hui (relevé commencé le 9 décembre)

- **Analyse d'APK sans rien exécuter** (`anyandroid inspect`). L'analyse est durcie contre les
  archives piégées et produit un verdict de compatibilité.
- **Applications de démonstration** affichées dans une vraie fenêtre Windows, avec cycle de vie
  Android et bouton Retour.
- **Runtime complet** : vrais threads Windows, ramasse-miettes, réflexion et JNI.
  `InvocationTargetException` garde sa cause, son message et sa pile, même construite par le
  bytecode de la libcore. `exec --profile` liste les méthodes les plus coûteuses (instructions,
  appels) ; sans l'option, les compteurs ne sont pas touchés.
- **Lecture des images système Android** (`anyandroid image`) : formats sparse, super, ext4 et
  EROFS compressé, APEX.
- **Vraie libcore d'Android 17** : collections, `Formatter`, concurrence, fichiers, jeux de
  caractères, `VarHandle` (champs, éléments de tableau et vues d'octets de `byte[]` et de `ByteBuffer`
  comme ART : ordre des octets, alignement, masque des modes d'accès), et **NIO.2 (`sun.nio.fs`, `FileDispatcherImpl`, `FileChannel`) sur VFS**.
  - **Réflexion, `MethodHandle`, annotations et `Proxy` comme dans ART** (e2e `host-libcore`) :
    `Method`, `Constructor`, `Field` et `AccessibleObject` sont les classes de libcore, créées
    avec les champs d'ART et servies par les natives d'ART portées (`Method.invoke`, `Field.get`
    et `set*` avec leurs conversions et leurs messages, signatures génériques, `MethodParameters`).
    `invokeExact` exige le type exact, `invoke` passe par `asType` et les transformateurs Java de
    libcore (`EmulatedStackFrame`). Les annotations sont créées par `AnnotationFactory`
    (valeurs par défaut, `toString`, `equals`), dans l'ordre du fichier DEX. Les classes proxy
    suivent `ClassLinker::CreateProxyClass`. Le contrôle d'accès de la classe appelante suit
    `VerifyAccess` d'ART (membre privé, protégé ou de paquet, classe d'un autre paquet pour
    `Constructor.newInstance`, messages d'ART). Limite : le chargeur de classes d'un proxy est
    ignoré (un seul espace de classes).
  - **POSIX résiduel** : `dup` et `dup2` partagent la description ouverte (position commune),
    `ioctlInt(FIONREAD)`, `fcntlInt`, `umask` ; `readv`/`writev` et les E/S groupées de
    `FileChannel`.
  - **`java.util.zip`** (`Deflater`, `Inflater`, flux GZIP, `CRC32`, `Adler32`) sur
    [miniz](../runtime/third_party/miniz/README.md) intégré, avec le comportement de zlib pour les
    vidages (répétés, ou dans un tampon trop petit) et un nombre plafonné de flux vivants ; les
    flux jamais fermés sont libérés avec leur `Inflater`/`Deflater` par le ramasse-miettes
    (exemple `zip-demo`).
  - **Cryptographie et TLS sur le vrai conscrypt** (11 décembre, e2e `host-crypto`) : la JNI de
    conscrypt (`libjavacrypto`, AOSP `android-17.0.0_r1`) et BoringSSL sont compilés dans
    AnyAndroid (`runtime/third_party/conscrypt`, `runtime/third_party/boringssl`) ; quand
    `NativeCrypto` charge `javacrypto`, `Runtime.nativeLoad` appelle son `JNI_OnLoad`, qui
    enregistre ses natives par `RegisterNatives`. Le fournisseur `AndroidOpenSSL` de l'APEX sert
    `MessageDigest`, `Mac`, `Cipher` (AES-GCM, AES-CBC, ChaCha20-Poly1305, RSA-OAEP), `Signature`
    (RSA, ECDSA), `KeyAgreement` (ECDH), `KeyFactory`, `CertificateFactory` et `SecureRandom` ;
    valeurs comparées à OpenSSL et pyca/cryptography. **TLS 1.3** entre un client et un serveur
    du processus par `SSLEngine`, par `SSLSocket` sur la boucle locale et **HTTPS** par
    `HttpsURLConnection`, et par les sockets sur descripteur (`ConscryptFileDescriptorSocket`, le
    descripteur du moteur traduit en socket Windows pour `SSL_set_fd`) ; un certificat inconnu est refusé par le magasin de confiance du système
    (`CertPathValidatorException`). JNI complétée pour cela : méthodes C++ de `JNIEnv`/`JavaVM`,
    `GetDirectBufferAddress`/`Capacity` (octets de l'hôte de la région de mémoire émulée d'un
    tampon direct), pointeur non nul pour un tableau vide (`Get<Type>ArrayElements`,
    `GetPrimitiveArrayCritical`), comme ART. Les 14 natives de condensé réécrites par le pont et
    leur test unitaire sont retirés. Écarts : l'APEX de l'image est une version Mainline postérieure
    à la balise (rappel `serverCertificateRequested(int[])`, natives TLS Channel ID retirées), pris
    en compte à la compilation (README de conscrypt) ; ses natives ECH et ML-KEM
    `*_public_key_from_seed` absentes de la balise lèvent `UnsatisfiedLinkError` ; BoringSSL
    sans assembleur préfère ChaCha20-Poly1305 à AES-GCM en TLS. Comme sur Android, conscrypt
    déréférence les adresses natives qu'on lui passe : un `long` forgé par l'application atteint
    la mémoire de l'hôte (dans le processus de l'application, comme sur un téléphone).
  - **Réseau sur Winsock** (e2e `host-net` et `host-nio`, application avec la permission
    INTERNET ; sans elle, `socket` échoue avec EACCES comme sur Android) : sockets TCP et UDP de
    `java.net`, délais, options, fermeture d'un socket bloqué depuis un autre fil ; noms résolus par
    le fichier `hosts` de l'image puis par le résolveur de l'hôte ; NIO réseau (canaux bloquants
    et non bloquants, sélecteur `EPoll`, `wakeup`, tubes, `pipe2`, datagrammes, canaux
    asynchrones, interruption d'une lecture) ; `getifaddrs` et `NetworkInterface` ; `sendmsg` et
    `recvmsg`. Toute attente se fait verrou global relâché.
  - **AF_UNIX** (e2e `host-libcore`) : flux, datagrammes et `SOCK_SEQPACKET`, noms abstraits et
    chemins (nœud S_IFSOCK du VFS), `socketpair`, `SCM_RIGHTS` (le descripteur reçu partage la
    description ouverte) et `SCM_CREDENTIALS`. Ce sont des sockets de la boucle locale réservés au
    processus : une connexion ou un datagramme venant d'un autre programme de l'hôte est rejeté.
    Limite : un datagramme AF_UNIX ne dépasse pas 65 499 octets (UDP de la boucle locale ; au-delà,
    EMSGSIZE, vérifié le 24 octobre), contre environ 212 Kio sous Linux.
  - **Liens symboliques** dans `/data` et `/sdcard` (fichiers hôtes marqués, comme Cygwin) ;
    `link` échoue avec EACCES, comme la politique SELinux d'Android 17 l'impose aux applications.
  - **Identités et processus de bionic** : `getpwuid`/`getpwnam` par la table AID d'Android
    (`u0_a0` pour l'application), limites (`RLIMIT_NOFILE` 32768), `capget`, `strsignal`,
    `memfd_create`, `mincore`, `sendfile`.
  - **Mémoire native émulée** : `Unsafe.allocateMemory` et les accès par adresse,
    `libcore.io.Memory`, `ByteBuffer` directs, `Os.mmap` (anonyme, ou copie privée d'un fichier)
    et `FileChannel.map`. Les adresses sont des valeurs étiquetées vérifiées à chaque accès, jamais
    des pointeurs de l'hôte, dans un budget global de 1 Gio. Une projection en lecture seule n'est
    lue qu'au premier accès, comme les pages d'un vrai `mmap`, et reste valable après la fermeture
    du descripteur. Limite : la libération des projections (`FileChannel.map`, `Os.mmap`) par
    leur `Cleaner`, quand le ramasse-miettes passe, n'a pas encore de test ; `munmap` explicite
    est testé.
  - **Références** : le ramasse-miettes vide les `WeakReference` et `PhantomReference` dont le
    référent n'est plus accessible et les remet à la libcore comme ART (`ReferenceQueue.add`, au
    point de sûreté suivant, jamais pendant la collecte). Le vrai `ReferenceQueueDaemon` les met
    en file et exécute les `sun.misc.Cleaner`, donc aussi les libérations de
    `NativeAllocationRegistry` (exemple `libcore-demo`, section « références »).
  - **Finaliseurs** (9 décembre) : comme ART, un objet dont la classe redéfinit `finalize()` est
    inscrit par `FinalizerReference.add` dès son allocation (`new-instance`, `clone`, JNI,
    réflexion) ; à la collecte, les références faibles sont vidées d'abord, puis chaque objet
    finalisable inaccessible est gardé vivant avec tout ce qu'il atteint, passé dans `zombie` et
    mis en file pour le vrai `FinalizerDaemon`, démarré avec le `ReferenceQueueDaemon` ; les
    `PhantomReference` sont traitées ensuite. Vérifié par `e2e-host-libcore` (ligne
    « finaliseurs » : au moins 17 objets finalisables sur 20 finalisés sur le `FinalizerDaemon`,
    le ramasse-miettes étant conservateur ; un objet ressuscité qui garde ce qu'il référence,
    références faibles vidées avant, exceptions de finaliseurs journalisées sans arrêter le
    démon). Les finaliseurs du framework s'exécutent désormais aussi
    (`BinderInternal$GcWatcher` appelle `handleGc`, branchée) ; aucune exception de finaliseur
    dans les 55 commandes e2e. Pas de `FinalizerWatchdogDaemon` : sa limite de 10 s, qui tue le
    processus, n'est pas appliquée ; microG n'a pas été relancé avec les finaliseurs.
  - **Bibliothèques natives** : `System.loadLibrary` réussit sans rien charger (chargeur ELF prévu
    en G4) ; l'absence n'apparaît qu'au premier appel d'une méthode native non fournie
    (`UnsatisfiedLinkError`).
- **Code d'hôte en Java** ([ADR-006](adr/ADR-006-demarrage-applications.md), jalon J0) : `runtime/android-host`
  est compilé par `javac` + D8 en `anyandroid-host.dex` (option active avec un JDK ≥ 17 et
  `-DAA_R8_JAR`), chargé après le chemin d'amorçage. Une méthode abstraite du framework qu'une
  classe d'hôte n'implémente pas répond une valeur neutre et est journalisée, au lieu
  d'`AbstractMethodError` (test `host-probe`).
- **`ServiceManager` local** (jalon J1) : `BinderInternal.getContextObject` et
  `ServiceManagerProxy.getNativeServiceManager` renvoient le gestionnaire de services de l'hôte
  (`aa.host.services.LocalServiceManager`, qui étend `IServiceManager.Stub`) ; le vrai
  `ServiceManager` du framework y enregistre et y retrouve les services, sans `Parcel`.
- **Vrais chargeurs de classes** (jalon J2) : l'APK est servi en lecture seule sous
  `/data/app/<paquet>/base.apk`. Les natives `DexFile` (`openDexFileNative`,
  `defineClassNative`, `getClassNameList`…) font fonctionner les vrais `PathClassLoader` et
  `DexClassLoader` de libcore. Une classe d'application rapporte le chargeur qui l'a définie
  (`getClassLoader`), et `Class.forName` passe par le chargeur demandé. Comme ART, la VM résout
  directement les chargeurs standard, sans une `ClassNotFoundException` par classe. Il n'y a qu'un
  seul espace de classes : une classe déjà définie est partagée entre les chargeurs, et l'espace
  d'amorçage gagne toujours.
- **Services système locaux** (jalon J3, en cours). Le service `package` s'appuie sur le vrai
  `PackageParser` d'Android 17, qui analyse l'APK servi par le VFS. Il fournit `ApplicationInfo`,
  `PackageInfo`, `ActivityInfo` et la résolution des intents (activité de lancement). Le service
  `permissionmgr` est aussi en place. `exec --trace-services` écrit chaque appel du framework à
  un service ; une méthode non implémentée y apparaît, renvoie une valeur neutre et ne bloque
  pas l'exécution (test `host-services`).
- **Expressions régulières** (`runtime/regex`). C'est un moteur compatible ICU, celui
  qu'utilise le `java.util.regex` d'Android : classes avec `&&` et `--`, propriétés
  `\p{…}`, groupes nommés, assertions avant et arrière, quantificateurs possessifs, régions,
  `hitEnd` et `requireEnd`. Il a été validé contre `java.util.regex` sur plus de 200 cas, et
  borne les pas et la pile de retour, puisque les motifs viennent de code non fiable.
- **Natives graphiques du framework** (`framework_*.cpp`), chacune vérifiée contre le jar :
  `RenderNode` et `Paint` comme magasins de propriétés avec les valeurs par défaut de HWUI ;
  le rendu des `VectorDrawable` (`Tree::draw` de HWUI : bitmap à la taille exacte des pixels,
  groupes, chemins remplis et tracés, découpes, chemins tronqués, dégradés, miroir RTL) ;
  `Path` sur le modèle de `SkPath` (contours, rectangles, ovales, rectangles arrondis avec la mise
  à l'échelle des rayons de `SkRRect`) et `Path.approximate` à l'identique de HWUI (les
  interpolateurs d'animation en dépendent) ; `PathParser` (chemins SVG de `VectorDrawable` :
  analyse et messages d'erreur de HWUI, arcs en coniques comme `SkPath::arcTo`, morphing) ;
  `Matrix` avec les formules de `SkMatrix` ; `Canvas` et `BaseCanvas` sur un vrai `SkCanvas`
  du Skia d'Android 17 ([ADR-008](adr/ADR-008-moteur-2d.md)), port de `SkiaCanvas` de HWUI
  (sauvegardes partielles et découpes persistantes, calques, ombres de `setShadowLayer`,
  `PaintFlagsDrawFilter`, formes, chemins, régions, bitmaps avec la mise à l'échelle des
  densités, 9-patchs en treillis, maillages, texte par la mise en page du moteur de texte puis
  des passes de glyphes, soulignés et barrés, texte sur un chemin) ; les effets des `Paint`
  (`BitmapShader`, dégradés, `ComposeShader`, filtres de couleur, de masque, effets de chemin) ;
  `Region` sur le modèle de `SkRegion` (bandes canoniques, opérations booléennes, itération et
  `toString` de Skia) ; l'arbre de `VectorDrawable` (groupes, chemins, valeurs par défaut et
  disposition des propriétés de HWUI, possédé par `VirtualRefBasePtr`) ; les ensembles d'animateurs
  d'`AnimatedVectorDrawable` (supports de valeurs, images clés, référence forte sur l'arbre, comme
  `PropertyValuesAnimatorSet` ; leur exécution sur le RenderThread n'est jamais demandée en rendu
  logiciel, où `AnimatedVectorDrawable` bascule sur son animateur Java) et les interpolateurs de
  `NativeInterpolatorFactory` (formules de HWUI) ; `Font`,
  `FontFamily` et `Typeface` avec les règles de style et de repli de minikin. La mesure et le rendu du texte attendent le moteur de texte (J6).
- **Annotations système des DEX** : `getEnclosingClass`, `getDeclaringClass`, `getSimpleName`,
  `isAnonymousClass` et `getDeclaredClasses` sont lus dans les annotations `InnerClass`,
  `EnclosingClass`, `EnclosingMethod` et `MemberClasses`. La casse Unicode
  (`Character.toUpperCase`…) vient des tables du système, et plus de la locale « C » de la
  bibliothèque C, qui ne convertissait que l'ASCII.
- **Système de fichiers virtuel** ([ADR-005](adr/ADR-005-systeme-de-fichiers-virtuel.md)).
  `/system` et `/apex` sont servis depuis l'image, et `/data` et `/sdcard` sont isolés dans un bac
  à sable. Le processus émulé ne voit ni les fichiers ni le nom d'utilisateur de l'hôte.
- **Vrai `framework.jar`** : `Log`, `TextUtils`, `Bundle`, `ArrayMap`, `Uri`, `Base64`, `JSONObject`,
  `Build` (identité honnête « AnyAndroid »), `Looper`/`Handler`, `SystemClock`, `Parcel` (aller-retour
  en octets d'un `Bundle` et d'un `Intent`), `Binder` local (`transact`), `SystemProperties.digestOf`
  (fournisseurs JCA) et `Resources.getSystem()` sur le vrai `framework-res.apk` (thème Material,
  `TypedArray`). L'exemple `framework-demo` les vérifie.
- **Ressources des applications en mode pont** (`anyandroid run`) : le `resources.arsc` de l'APK est
  chargé avec la configuration de l'appareil (langue de Windows ou `--locale`). `Resources`
  (`getString`, `getText`, `getColor`, `getDimension…`, `getInteger`, `getBoolean`, `getIdentifier`,
  `getResourceName`), `Context.getString(id, args…)`, `TextView.setText(int)`, `Activity.setTitle(int)`,
  `Toast.makeText(…, int, …)` et le titre `@string/` du manifeste.
- **Mises en page XML** : `LayoutInflater` gonfle `res/layout` dans les vues du pont
  (`setContentView(R.layout.x)`, `inflate`, `<include>`, `<merge>`, `android:onClick`, attributs
  courants : id, texte, indice, orientation, tailles, couleurs, poids, visibilité, activation).
  L'APK `resources-demo` le vérifie en français et en anglais.
- **Contexte** : `Context.getSystemService()` (seul `layout_inflater` en mode pont).
  `getFilesDir()`, `getCacheDir()` et `getDataDir()` restent non pris en charge : le pont ne
  définit pas `java.io.File` (ils viendront de framework.jar, ADR-002).

## Ce qui est en cours (G3)

**Les ressources Android** (`runtime/resources`). C'est l'équivalent d'AssetManager2 de
libandroidfw : sans lui, aucune application ne peut lire ses textes, ses couleurs, ses thèmes ni
ses mises en page.

- Fait :
  - lecture de `resources.arsc` : pools de chaînes UTF-8/UTF-16 et styles, entrées compactes, types
    creux, bibliothèques partagées ;
  - choix de la meilleure variante selon la configuration : langue avec script, densité, taille
    d'écran, mode nuit… avec les règles exactes d'AOSP ;
  - styles avec héritage, thèmes et résolution d'attributs de `TypedArray` ;
  - XML compilé (mises en page) ;
  - tests unitaires complets en mémoire pour `runtime/resources` (`test_resources.cpp`, 10 tests) ;
  - `apkgen build --res` compile un dossier `res/` (valeurs, mises en page, langues) en
    `resources.arsc` et XML binaire, sans SDK Android ; `--r-txt` donne les identifiants `R` ;
  - implémentation de `sun.nio.fs` sur le VFS (`libcore_nio.cpp`) débloquant les dépendances NIO.
- Vérifié sur le vrai `framework-res.apk` d'Android 17 avec la commande
  `anyandroid resources <apk> --get string/cancel --locale fr-FR` (résultat : « Annuler »), et
  par le vrai framework : la section `resources` de `framework-demo` passe par
  `Resources.getSystem()`, un thème et un `TypedArray`.
- Les natives Java correspondantes sont écrites : `AssetManager`, `ApkAssets`, `StringBlock` et
  `XmlBlock`, plus de 90 méthodes.
- En mode pont, `Context`, `Activity`, `TextView`, `Toast` et `LayoutInflater` sont branchés sur
  les ressources de l'APK (`android_res.cpp`).

## Reprise : où en est le travail (2026-10-16)

Un agent qui reprend le développement seul part de [HANDOFF.md](HANDOFF.md) : environnement,
outils, conventions, état, prochaines étapes et règles.

**Jalon J4 atteint : démarrage direct d'une application** (ADR-006). Le test e2e `launch` passe :
sur le vrai code d'Android 17, l'`Application` puis `MainActivity` vont jusqu'à `onCreate`,
`onStart`, `onResume` et « activité au premier plan ». Le lanceur Java d'hôte
`aa.host.Launcher` (`runtime/android-host/java/aa/host/Launcher.java`) reproduit
`ActivityThread.attach`, le début de `handleBindApplication` et le démarrage à la Robolectric. Pour
le relancer (ou `tools/dev/launch.sh`) :

```
anyandroid exec --bootclasspath <libcore17> --system-image <system.img> --trace-services \
    build/samples/basic-activity.apk aa.host.Launcher com.anyandroid.samples.basic
```

Ce qui passe, avec le vrai code d'Android 17 :
- `ActivityThread`, `Instrumentation`, le `ServiceManager` local et les services `package`,
  `permissionmgr`, `window`, `display`, `input_method`, `accessibility`, `activity_task`
  (`getActivityClientController`, `setTaskDescription`), `activity` (`getContentProvider` et les
  intentions différées de `PendingIntentController` : une par clé, `FLAG_NO_CREATE`,
  `FLAG_CANCEL_CURRENT`, `FLAG_UPDATE_CURRENT`, refus d'AMS, annulation qui retire les alarmes,
  vérifiés par e2e `host-services` ; leur **envoi** n'est pas encore fait) et
  `account` (port réduit d'`AccountManagerService`, voir « microG » plus bas) et
  `content` (`ContentService` d'AOSP : observateurs de contenu par arbre de segments d'URI,
  `notifyChange` avec `NOTIFY_SKIP_NOTIFY_FOR_DESCENDANTS` et sans auto-notification, vérifié par
  e2e `host-services` avec de vrais `ContentObserver` ; pas d'adaptateurs de synchronisation) et
  `alarm` (comptabilité d'`AlarmManagerService` : contrôles de `set`, remplacement par
  `PendingIntent` ou écouteur, prochaine alarme de réveil, alarmes exactes selon la version cible ;
  livraison à l'heure par un fil dédié : un `PendingIntent` de service démarre le service de
  l'application (`ActiveServices` réduit : création, arguments, arrêt), un écouteur reçoit `doAlarm` ;
  un `PendingIntent` de diffusion est diffusé, un `PendingIntent` d'activité ouvre l'activité) ; `power` (verrous de
  réveil comptés, sans effet sur le PC), `thermalservice` (vide) et `platform_compat` (règles de
  compatibilité par uid) ; `notification` publie, met à jour, annule et liste les notifications (non
  affichées : pas de barre d'état), dont celle d'un service au premier plan (`startForeground`) ;
  `activity` porte les diffusions (récepteurs enregistrés et du manifeste, ordonnées, collantes,
  protégées, `PendingIntent` de diffusion ; e2e `process-broadcast`), sans diffusions du système ;
  `notification` gère aussi les canaux et groupes de canaux (`PreferencesHelper` : création, mise à
  jour où l'importance ne peut que baisser, suppression et restauration, canal par défaut sous
  l'API 26, copies comme après un `Parcel`), et les caches du framework sont invalidés comme par
  `system_server` (`SystemCaches`, sur la projection en écriture de la mémoire partagée) ; pas de
  fichier de règles persistant ni de réglages utilisateur ;
- **SQLite** (e2e `host-sqlite`, et la base `alarms.db` de DeskClock) : SQLite 3.50.6 d'AOSP sur le
  système de fichiers virtuel (VFS de SQLite réécrit : verrous entre connexions du processus,
  mémoire partagée du mode WAL en mémoire, attente verrou global relâché), natives de
  `SQLiteConnection`, `CursorWindow` (port de libandroidfw, fenêtres de 16 Kio puis 2 Mio) et
  `SQLiteGlobal`, exceptions d'`SQLiteCommon`, collations `LOCALIZED` et `UNICODE` par l'ICU4J
  de la libcore. Manquent : fenêtres parcellisées (fournisseurs d'autres processus),
  `executeForBlobFileDescriptor`, fonctions d'agrégat, `SQLiteRawStatement`,
  `PHONE_NUMBERS_EQUAL` et `_TOKENIZE` ;
  le fournisseur `settings` est un vrai `ContentProvider` du framework côté hôte
  (`SettingsProvider` : `Settings.Global`, `Secure`, `System` et les drapeaux de `DeviceConfig`
  persistés dans `/data/system`, protocole `call` de la plateforme ; `ANDROID_ID` est un
  tirage aléatoire de 64 bits fait au premier usage et conservé, jamais dérivé de l'hôte).
  Les seules méthodes encore « (non implémentée) » de la trace de `launch` sont
  `DisplayService.getOverlaySupport` (valeur neutre) ;
- les méthodes d'expressions régulières de `String` (`matches`, `replaceAll`, `replaceFirst`,
  `split` sur une vraie expression) passent par `java.util.regex` en mode libcore. `ServicesProbe` vérifie que chaque méthode
  publique de ces services surcharge bien une méthode de l'interface du vrai framework (une
  déclaration de `stubs/` décalée compilait sans jamais être appelée) ;
- `Typeface.loadPreinstalledSystemFontMap()` : `fonts.xml` est lu, les 208 polices de
  `/system/fonts` sont projetées (lues seulement au premier accès) et les `Font`, `FontFamily` et
  `Typeface` de minikin construits ;
- `LoadedApk`, le vrai `PathClassLoader` de l'APK, l'`Application`, `ContextImpl`,
  `Activity.attach` et sa `PhoneWindow` ;
- `MainActivity.onCreate` construit ses vues (`TextView` avec `Paint` et `Typeface`, fonds
  `RippleDrawable`/`GradientDrawable` avec `Path`) puis appelle `setContentView` : `DecorView`
  est créée, ses interpolateurs d'animation (`Path.approximate`) aussi, et la mise en page du
  décor est gonflée (`Toolbar` et ses `ImageView`, avec `Matrix`) ; l'icône par défaut
  (`AdaptiveIconDrawable` et ses `VectorDrawable`) passe par `PathParser`, `Canvas`, `Region` et
  l'arbre de `VectorDrawable` ;
- `onStart`, puis `onResume` : `AutofillManager` lit `DeviceConfig` par le fournisseur `settings`,
  et `EventLog` tient ses événements dans le journal de débogage.

- **Sous-système d'images opérationnel** :
  - Décodeur PNG (miniz zlib, unfiltering Paeth/Sub/Up/Average, conversion ARGB_8888) ;
  - Parsing et injection des chunks 9-patch AOSP (`npTc`, optical insets `npLb`, outlines `npOl`) ;
  - Natives Java d'`android.graphics.NinePatch` (`isNinePatchChunk`, `validateNinePatchChunk`, `nativeFinalize`) ;
  - Natives Java d'`android.graphics.Bitmap` (`nativeCreate`, `nativeGetPixel`, `nativeSetPixel`, `nativeRowBytes`, `nativeErase`, `nativeCopy`, `nativeSameAs`, cycle de vie et allocation) ;
  - Natives Java d'`android.graphics.ImageDecoder` (`nCreate` sur assets décompressés d'APK, flux et mémoire, `nDecodeBitmap`, `nGetSampledSize`).

**J5 en cours : démarrage par les vrais gestionnaires.** `aa.host.ProcessLauncher` lance
`ActivityThread.main` ; `attach` appelle `IActivityManager.attachApplication`, le lanceur répond
par `bindApplication` (avec les arguments de `system_server` pour une application ordinaire) puis
par une `ClientTransaction` (`LaunchActivityItem`, `ResumeActivityItem`). Sur la vraie boucle
principale, `handleBindApplication` crée l'`Application`, puis `TransactionExecutor` exécute
`handleLaunchActivity` et `handleResumeActivity` : `onCreate`, `onStart`, `onResume`. Ensuite
`WindowManager.addView` → `ViewRootImpl` → `IWindowSession.addToDisplayAsUser` ouvre la fenêtre
logique (cadres 1080×1920, inset, configuration fusionnée, paire d'`InputChannel`),
`activityResumed` est reçu, le vsync à 60 Hz (`DisplayEventReceiver`, minuteurs de la file native
servis par `nativePollOnce`) déclenche `performTraversals`. La hiérarchie entière se mesure, texte
compris (`BoringLayout` et `StaticLayout`). `relayoutWindow` crée la surface côté application
(Android 17 la crée hors de l'arbre des couches, `NOT_ADD_TO_ROOT`, et la confie au gestionnaire
de fenêtres, qui la rattache sous la couche de la fenêtre : voir J9), `IWindowSession.relayout`
renvoie les cadres avec une `WindowConfiguration` plein écran, puis `BLASTBufferQueue` fournit la
`Surface`. La mise en page se fait à la taille et à la densité de l'écran (420 dpi : la
configuration globale est calculée comme `DisplayContent.computeScreenConfiguration`, avec
`ro.sf.lcd_density`) et `drawSoftware` verrouille la surface : **la fenêtre est dessinée**
par le Skia d'AOSP dans le tampon de la `Surface` (fond de `DecorView`, barre d'action avec son
titre, les deux `TextView` de l'activité, bouton Material avec son ombre et son texte), l'image
est publiée (`unlockCanvasAndPost`), la synchronisation de `SurfaceSyncGroup` se termine et
l'activité passe au premier plan. Comme zygote (`preloadCompatConfig`), `ProcessLauncher`
précharge les règles de compatibilité de `/system/etc/compatconfig` : chaque changement suit la
version cible de l'application (sans elles, tous étaient actifs, dont `ENFORCE_EDGE_TO_EDGE`
qui plaçait le contenu sous la barre d'action pour une application ciblant l'API 34).
`exec --frame-out <fichier.png>` écrit chaque image publiée ; le test e2e `process-launch`
vérifie ce démarrage et l'image de 1080×1920 qu'il produit, avec des sondes de pixels lues par
`anyandroid image probe` (barre d'action et titre, lettres des deux `TextView`, bouton, fond).

**J6 atteint : moteur de texte et shaping complets.** Android mesure et met en forme le texte avec minikin, sur HarfBuzz (mise en
forme) et sur FreeType via Skia (métriques et avances, avec l'indication `FT_LOAD_TARGET_NORMAL`
sans auto-hinter). AnyAndroid reprend les mêmes composants, aux versions d'AOSP : FreeType 2.13.2
(miroir AOSP, configuration d'Android) et HarfBuzz 10.2.0, réduits aux fichiers utiles dans
`runtime/third_party` ([ADR-007](adr/ADR-007-moteur-de-texte.md)). La logique de minikin (choix de la police par couverture, mise en forme par
mots, espacements) et celle du scaler FreeType de Skia sont réécrites d'après le code d'AOSP. Sont pleinement branchés :
- les natives de mesure de `Paint`, ainsi que `MeasuredText` et `LineBreaker` : coupure gloutonne et optimale de minikin, frontières de lignes de l'ICU4J de la libcore, césure aux traits d'union et tirets conditionnels ;
- `TextRunShaper` et `PositionedGlyphs` (`nativeShapeTextRun` pour `char[]` et `String`, tranche de contexte, direction LTR et RTL, et l'ensemble des 14 getters et libération de `PositionedGlyphs` avec les poignées `Font` de minikin/HWUI dans la table `0x1129`). Les motifs de césure `.hyb` attendent `Hyphenator.init`.

**J7 atteint : moteur 2D logiciel complet sur le Skia d'Android.** Les natives de dessin reprennent `SkiaCanvas` de HWUI
sur un `SkCanvas` posé sur les pixels des bitmaps et des tampons de fenêtre (RGBA prémultiplié,
l'ordre d'Android) ; les polices du moteur de texte deviennent des `SkTypeface` FreeType comme
dans `MinikinFontSkia` ([ADR-008](adr/ADR-008-moteur-2d.md)). Ajoutés le 17 octobre, couverts par des tests unitaires mais pas encore exercés par une vraie
application :
- `RenderNode` avec calcul exact de la matrice 2D affine et des rotations 3D par caméra `Sk3DView` (`rotationX`, `rotationY`, `rotationZ`, `camera_distance`) pour `nGetTransformMatrix` et `nGetInverseTransformMatrix` ;
- tracé direct de glyphes `BaseCanvas.nDrawGlyphs` avec `SkTextBlob` et `SkTypeface` ;
- AGSL complet : `RuntimeShader` et `RuntimeColorFilter` avec compilation de shaders personnalisés, mise à jour des variables d'uniforme (scalaires, vecteurs, tableaux, couleurs, entiers) et liaison des enfants shaders et filtres de couleur.

**J8 fait : l'écran dans une fenêtre Win32, et les entrées jusqu'au vrai framework.** `exec
--window` montre les images publiées par le vrai framework dans une fenêtre Win32 (mise à
l'échelle avec les proportions de l'écran, sur son propre fil) ; la fermer termine le processus.
La souris et le clavier de la fenêtre atteignent l'application comme sur un téléphone :
- un **répartiteur d'entrées** (`input_dispatcher.cpp`) reproduit InputDispatcher : les fils de
  l'hôte déposent les événements dans une file protégée ; un fil répartiteur, qui ne prend le
  verrou global que le temps de les remettre, choisit la fenêtre comme InputDispatcher (le toucher
  à la fenêtre visible et touchable la plus haute sous le point, une fenêtre de toast
  `NOT_TOUCHABLE` ne volant jamais un clic ; les touches et le texte à la fenêtre qui a le focus)
  et les publie sur le canal de la fenêtre, avec sa transformation. La liste des fenêtres vient du
  service `window` de l'hôte (`InputWindows`, ordre z des types de fenêtres d'Android) ;
- le `Looper` de la fenêtre lit son canal comme `NativeInputEventReceiver` : vrais `MotionEvent`
  et `KeyEvent`, `InputEventReceiver.dispatchInputEvent` (statique dans Android 17), mouvements
  regroupés jusqu'à l'image suivante, fin des événements (`finishInputEvent`) rapportée ;
- `FrameWindow` : bouton gauche = doigt (capture, conversion par le cadre de l'image, appuis dans
  les bandes ignorés), les autres boutons, le survol et la molette = souris (ci-dessous), clavier (ci-dessous), Échap = BACK ;
- `exec --input "<étapes>"` (appuis, touches, texte, attentes d'images et de stabilisation) et
  `--trace-input` rendent les tests déterministes.

Preuves : `e2e-process-input` (deux clics sur le bouton de l'exemple : `View.onClick` du vrai
framework, le libellé devient « Clics : 2 », sondes de pixels), `e2e-process-back` (BACK sur
l'activité racine, lancée depuis l'écran d'accueil : comme Android 12+, la tâche passe en
arrière-plan, `onPause` et `onStop` sans `onDestroy` ; sans écran d'accueil à montrer, le
processus se termine), chaque test lancé trois fois à
l'identique ; et deux vrais clics de souris dans la fenêtre Win32 (sous Xvfb) donnent la même
image. Le clic joue un son (`View.playSoundEffect`) : le service `audio` répond comme
`AudioService` (l'effet sonore du clic n'est pas encore joué).

**La souris du PC est une souris d'Android, et plusieurs doigts passent** (2 janvier). Avant, la fenêtre n'envoyait qu'un
doigt et la molette : pas de clic droit, rien au survol, pas de zoom à deux doigts, et la molette ne faisait rien sur une page web.
- Le bouton gauche reste un doigt, pour lequel les applications sont faites. Les clics droit et du milieu, le survol et la
  molette viennent du périphérique « PC Mouse », dans l'ordre de `CursorInputMapper::sync` ; le répartiteur tient le survol
  (`ACTION_HOVER_ENTER`, `MOVE`, `EXIT` par fenêtre) comme InputDispatcher. Le clic droit devient donc le clic contextuel
  d'Android, et la forme du pointeur demandée par l'application (`PointerIcon`) est celle de Windows la plus proche.
- Ctrl + molette, et le pincement d'un pavé tactile que Windows donne ainsi, sont le pincement de pavé tactile d'Android 17
  (deux doigts autour de la souris, `CLASSIFICATION_PINCH`). Les boutons latéraux sont Retour et Suivant.
- Un écran tactile de PC donne tous ses doigts (`WM_POINTER`, classe `Fingers`), chacun avec l'identifiant qu'Android lui
  donnerait.
- Un doigt vient du périphérique « Touchscreen » : `MotionEvent.getDevice()` ne rend plus null.
- Une page web reçoit la souris, la molette (64 pixels de la page par cran, comme sur Android) et plusieurs doigts.
- Preuves : e2e `process-mouse` (périphériques, ordre des événements, clic contextuel, pointeur, échelle trouvée par le
  vrai `ScaleGestureDetector`) et `process-webview-mouse`, trois passages chacun ; unitaires `input_fingers*`,
  `input_mouse*`, `input_scripts*` ; la vraie fenêtre, sur un bureau Windows privé : survol, clics droit et du milieu, molette dans les deux sens,
  Ctrl + molette, bouton gauche et bouton Retour, aux positions exactes.
- Limites : tous les doigts d'un geste vont à la fenêtre du premier (pas de geste partagé entre deux fenêtres), une image
  de pointeur propre à l'application devient une flèche, pas de stylet. L'écran tactile n'est **pas vérifié** sur un vrai
  matériel : ce PC n'en a pas.

**Le clavier du PC est un clavier physique d'Android** (1er janvier). Avant, la fenêtre n'envoyait que des caractères : Ctrl+C,
Ctrl+V et Ctrl+A n'arrivaient jamais à l'application, une touche tenue (un jeu qui avance avec W) ne se voyait pas, et une
lettre accentuée partait en `ACTION_MULTIPLE`, qu'ignorent Compose et les pages web.
- `backends/input/pc_keyboard.cpp` lit la disposition choisie dans Windows et en fait une surcouche `.kcm`, comme les fichiers de
  dispositions d'Android (mêmes codes que son `french.kcm`) : majuscules, verrouillage, AltGr, accents morts. Un changement de
  disposition est suivi pendant que l'application tourne.
- L'application voit un appareil d'entrée « PC Keyboard » (`InputService`, numéro 2), `Configuration.keyboard` vaut QWERTY et le
  clavier n'est pas caché. C'est le code d'Android qui compose `^` + `e`, colle et annule.
- Chaque touche a son appui, ses répétitions et son relâchement, son code de position Linux, les modificateurs gauche et droit.
  Quand la fenêtre perd le clavier, les touches tenues sont relâchées. Ce que tape une méthode de saisie ou un programme reste du
  texte.
- `AA_HOST_KEYBOARD` (un fichier `.kcm`) donne ce clavier à un lancement sans fenêtre ; les scripts ont `keys CTRL+A` et
  `keyboard <fichier>`.

Preuves : 5 tests unitaires `keyboard_*`, dont un sur la disposition active de Windows ; e2e `process-keyboard` sur le vrai
framework (A, é, ê par accent mort, €, tout sélectionner, copier, coller, annuler, puis une disposition russe), vingt passages
identiques par dix à la fois. À la main, sur la vraie fenêtre, dans un bureau Windows séparé et avec la disposition AZERTY du
PC : lettres, accents, `€`, `@`, accent mort, touche tenue, Ctrl+A. Le changement de disposition n'est prouvé que par script, pas
dans la vraie fenêtre. Restent : les touches multimédias, et deux caractères par touche (l'arabe « لا » part en texte).

**Les méthodes de saisie de Windows** (2 janvier). Aucun éditeur n'avait de méthode de saisie : le japonais, le chinois, le coréen et
les emoji arrivaient par `ACTION_MULTIPLE`, que Compose ignore, et le texte en cours de composition ne se voyait pas.
- `InputMethodService` suit `InputMethodManagerService` d'Android 17 : le client dont la fenêtre a le focus obtient une session, et le
  texte passe par la connexion d'entrée de l'éditeur (`commitText`, `setComposingText` avec la clause convertie et le curseur dans le
  texte composé), dans l'ordre des touches. Un mot de passe ou un nombre ne compose pas ; une vue sans texte reçoit des touches.
- Dans la fenêtre, IMM32 (`windowing/input_method.cpp`) : les candidats à côté du curseur de l'application (`CursorAnchorInfo`), la
  composition finie quand on touche ailleurs, abandonnée quand l'application change son texte.
- Une page web reçoit `compositionstart`, `compositionupdate` et `compositionend` comme dans Chrome. Elle ne dit pas où est son
  curseur : les candidats n'y sont pas à côté.
- Service `textservices` : aucun correcteur orthographique (celui de LatinIME, dans l'image, n'est pas cherché).

Preuves, trois passages : e2e `process-input-method` (champ de texte, éditeur qui n'a que sa connexion d'entrée, mot de passe, vue),
`process-settings-compose-field` (la recherche des Paramètres, en Compose), `process-webview-input-method` ; test unitaire
`input_methods_of_windows_compose_in_the_editor` : la vraie fenêtre et les fonctions de Windows, sur un bureau caché. À la main, le
nom d'un contact dans Contacts. **Non essayé** : une vraie méthode de saisie et le panneau des emoji (Windows + point) sur le bureau ;
ce PC n'a pas de clavier japonais ni chinois, et l'ajouter est le choix du propriétaire.

**Un seul presse-papiers pour le PC et l'application** (1er janvier). Celui d'Android restait dans l'application : rien ne passait
de Windows à elle, ni l'inverse. `ClipboardService` fait maintenant comme celui de l'émulateur d'Android
(`EmulatorClipboardMonitor` : un clip « host clipboard » posé par le système) : texte dans les deux sens, et sa mise en forme (HTML).
- L'application ne lit le presse-papiers de Windows que si elle le demande, et seulement pendant que la fenêtre a le clavier : ce qui
  est copié pendant que l'on travaille ailleurs ne lui est pas montré. Ses écouteurs sont prévenus au retour dans la fenêtre.
- Un mot de passe (`EXTRA_IS_SENSITIVE`) part avec les marques qui le tiennent hors de l'historique et du nuage de Windows ; un
  texte que Windows marque ainsi arrive comme sensible.
- Sans fenêtre, le presse-papiers reste celui de l'appareil ; l'étape de script `copy` en donne un faux. **Aucun test ne touche au
  presse-papiers de l'utilisateur** : le test unitaire ouvre une station de fenêtres Windows à lui.

Preuves : tests unitaires `clipboard_html_format` et `clipboard_of_windows_is_that_of_the_device` ; e2e `process-clipboard-pc`, trois
passages, et `process-clipboard` inchangé. À la main, la vraie fenêtre dans une station de fenêtres séparée : Ctrl+C lu dans Windows,
texte de Windows collé, texte copié pendant que la fenêtre n'a pas le clavier invisible jusqu'à son retour.

**Images et fichiers copiés** (2 janvier). Entre applications, une adresse `content://` passait sans la permission de la lire : une
image copiée dans l'une ne se collait pas dans une autre. Comme `ClipboardService` d'Android 17 (`checkDataOwner`,
`addActiveOwnerLocked`, `revokeUris`), seul celui qui peut donner l'adresse la copie, et celui qui lit le presse-papiers peut la lire
tant qu'elle y est. Avec Windows, sans texte : les fichiers copiés dans l'Explorateur, ou l'image d'un autre programme (« PNG », sinon
CF_DIB ou CF_DIBV5), sont des adresses de `HostFiles`, un fournisseur en lecture seule du shell. L'application en sait le nom, la
taille et le type, jamais le chemin sur le PC. Une image copiée par une application va sur le presse-papiers de Windows.
Preuves : e2e `process-clipboard-uri` et `process-clipboard-files`, tests unitaires `clipboard_*`, trois passages chacun. Restent : un
fichier autre qu'une image copié par une application, qui ne va pas à Windows ; les fichiers virtuels (pièces jointes d'Outlook).

**Le glisser-déposer** (2 janvier). `View.startDragAndDrop` rendait `false`. `DragDrop` suit `DragDropController`, `DragState` et
`DragAndDropPermissionsHandler` d'Android 17 : le geste est retiré à la vue qui commence le glissement, les fenêtres qui peuvent
recevoir l'apprennent, l'ombre suit le doigt ou la souris et revient à sa place si personne ne prend, et celui qui reçoit obtient la
permission de lire ce qui est donné. Un fichier, une image ou un texte glissé d'un autre programme de Windows sur la fenêtre (OLE) est
un glissement du shell.
Preuves, trois passages : e2e `process-drag` (d'une vue à l'autre, dans un champ de texte, depuis le PC) et `process-drag-between` (un
fichier privé de Contacts glissé dans une autre application, lisible le temps de la permission et lui seul) ; test unitaire de
l'`IDropTarget` avec un vrai `IDataObject`.
**Non essayé** : un vrai glissement depuis l'Explorateur, que Windows ne permet pas sur un bureau privé et que le propriétaire doit
faire à la main. Non fait : glisser d'une application vers Windows, ou d'une fenêtre d'AnyAndroid à une autre.

**Les types de fichiers** (2 janvier). `RuntimeInit.preForkInit` n'était appelé nulle part : `MimeTypeMap` et `URLConnection` n'avaient
que la petite table de libcore, et un `.png` donnait `application/octet-stream` dans toutes les applications. Il l'est maintenant avant
tout `main`, comme par zygote (e2e `process-region`, `process-region-default`).

**Son : `AudioTrack` et la sortie audio** (10 décembre). Un mélangeur comme le `MixerThread`
d'AudioFlinger (`framework-bridge/audio_flinger.cpp`) : une sortie principale 48 kHz stéréo,
mélangée par périodes de 10 ms sur son propre fil (conversion en flottant, rééchantillonnage
linéaire, mono étalé sur les deux voies, volume, écrêtage), vers le périphérique par défaut de
l'hôte (`waveOut`), ou seulement cadencée sans périphérique. Les natives d'`AudioTrack`
(`framework_audio_track.cpp`, d'après `android_media_AudioTrack.cpp`) : `MODE_STREAM` (tampon
circulaire, écriture bloquante qui attend la place, GIL relâché) et `MODE_STATIC` (copie dans le
tampon depuis son début, boucles, `reloadStaticData`), `stop` qui joue ce qui reste, `pause`,
`flush`, tête de lecture, marqueur et notifications périodiques livrés par un fil de rappel
autorisé à appeler Java (`postEventFromNative`), `getMinBufferSize` comme
`AudioTrack::getMinFrameCount`, sessions et identifiants de lecteurs comme
`AudioFlinger::newAudioUniqueId`, limites de `system/audio.h` (`AudioSystem`). Le service
`audio` enregistre les lecteurs comme `PlaybackActivityMonitor` (`trackPlayer`, `playerEvent`,
`releasePlayer`). `exec --audio-summary` coupe le périphérique et résume chaque piste à la fin
(trames lues et rendues, crête, somme de contrôle : déterministe). Preuve : e2e `process-sound`
(exemple `sound-demo` : un la de 441 Hz statique à 22050 Hz mono avec marqueur, puis un créneau
de 1 kHz en flux stéréo flottant à 48 kHz), lancé trois fois ; joué aussi sur la sortie de l'hôte.
Non faits : plus de deux voies, sortie directe ou déchargée,
`VolumeShaper`, effets, routage.

**Service `netstats`** (10 décembre), d'après `NetworkStatsService` (module Connectivity,
android-17.0.0_r1) : `TrafficStats` s'initialise dans chaque application (plus de « No service
published for: netstats ») et compte le trafic. Sur un téléphone le service lit ce que le
programme eBPF de netd compte ; ici le pont compte les sockets internet du processus
(`libcore_net.cpp`, `recv_into`/`send_from` et les chemins directs) : la boucle locale jamais
comptée (comme `netd.c`), octets des charges utiles, paquets estimés (un par datagramme, un par
1448 octets d'un flux). `getUidStats` (l'UID de l'appelant, ou tous pour le système), `getTotalStats`,
`getIfaceStats` (pas de compte par interface : rien n'est rattaché à `eth0`), pas d'interface
mobile, cache côté client désactivé. Preuve : e2e `host-netstats` (un datagramme vers la boucle
locale : +0 ; vers 192.0.2.1 : +64 octets, +1 paquet). Non faits : sessions de
`NetworkStatsManager` (`querySummary`, historique), rappels d'usage, fournisseurs, historique
persistant.

**Son : `MediaPlayer`** (10 décembre). Le lecteur est dans le processus
(`framework_media_player.cpp`) : la machine à états de `mediaplayer.cpp` (libmedia) devant ce que
NuPlayer fait d'un fichier audio. Sources : chemin ou URI `file://`, descripteur avec décalage et
longueur, `MediaDataSource` (lu par `readAt`). `prepare`/`prepareAsync` décodent le fichier entier
(`media_decoder.cpp` : WAV PCM 8 à 32 bits et flottant, Ogg Vorbis sur Tremolo, la copie d'AOSP de
`libvorbisidec`) puis envoient `MEDIA_SET_VIDEO_SIZE (0, 0)` et `MEDIA_PREPARED` ; un format non
décodable donne `MEDIA_ERROR (1, -1010)` (« Prepare failed.: status=0x1 » en synchrone). `start`,
`pause`, `stop`, `seekTo`, position, durée, boucle et volume suivent les états de libmedia avec les
événements de `NuPlayerDriver` (`MEDIA_STARTED`, `PAUSED`, `STOPPED`, `SEEK_COMPLETE`,
`PLAYBACK_COMPLETE` du fil de rappel). Autour : `AssetManager.openNonAssetFd`/`openFd` donnent un
descripteur de l'APK avec le décalage d'une entrée stockée (`AssetManager2::OpenNonAssetFd`,
`android.resource://` et `res/raw`) ; `AudioProductStrategy` relie types de flux et attributs
comme la politique audio par défaut ; le service `audio` accorde le focus audio, donne les volumes
des flux (voir « Volumes et mode de sonnerie ») et aucun `IRingtonePlayer` (pas de SystemUI). Preuves : e2e `process-sound`
(une vraie alarme Ogg de l'image, `Alarm_Beep_02.ogg` : 250 ms, `seekTo(100)`, lecture jusqu'à la
fin ; un fichier qui n'est pas du son : `onError(1, -1010)`), lancé trois fois ;
`process-deskclock-timer-expired` : **la sonnerie de DeskClock joue** à l'expiration du minuteur
(sa sonnerie Ogg de `res/raw`, en boucle), lancé trois fois. Non faits :
sous-titres, flux réseau, DRM, vitesse de lecture ; décodage entier à la préparation.

**Son : `SoundPool`** (10 décembre), d'après `media/jni/soundpool` (SoundManager, Sound,
StreamManager, Stream) : `load` lit le fichier puis le décode sur un fil à part (au plus 1 Mo de
PCM 16 bits, comme `kDefaultHeapSize` ; plus de 192 kHz ou de 12 voies : `BAD_VALUE`) et rend
`SAMPLE_LOADED` avec l'identifiant et l'état ; `play` vérifie ses arguments comme
`SoundPool::play` et prend un flux comme `StreamManager::queueForPlay` (libre sous `maxStreams`,
sinon le flux de plus basse priorité non supérieure, arrêté, sinon aucun) ; un flux est une piste
statique à la fréquence du son fois la vitesse, avec ses boucles ; `pause`, `resume`, `stop`,
`setVolume`, `setRate`, `setLoop`, `setPriority`, `autoPause`, `autoResume`, `mute`, `unload`.
Preuve : e2e `process-sound` (le vrai `Effect_Tick.ogg` de l'image chargé puis joué à double
vitesse, un second flux de priorité inférieure refusé, un fichier qui n'est pas du son rendu en
erreur), lancé trois fois. Non faits : identifiants de flux du hachage parfait de `StreamMap`
(séquentiels ici).

**Son : MP3** (10 décembre) : `media_decoder.cpp` découpe le flux comme `MP3Extractor` (balise
ID3v2 sautée, trames Layer III de MPEG 1, 2 et 2.5, trame Xing/Info écartée) et le décode comme
`C2SoftMp3Dec` sur le décodeur de PacketVideo d'AOSP (`runtime/third_party/mp3dec`, sans
modification) : une trame sans ses données principales joue en silence, le retard du décodeur
(529 échantillons) est retiré au début et rendu en silence à la fin. apkgen stocke sans
compression les fichiers multimédias des `assets` (liste `kNoCompressExt` d'aapt), ce qu'exige
`AssetManager.openFd`. Preuve : e2e `process-sound` (un MP3 des assets de l'exemple, 1 s à 440 Hz
fait par ffmpeg et versionné en hexadécimal : `openFd`, `prepare`, 1044 ms joués jusqu'au bout),
lancé trois fois. Depuis : l'AAC le 23 décembre, le FLAC le 26, Opus et le délai de l'encodeur LAME le 27 (voir
`MediaExtractor` plus bas).

**Codecs : `MediaCodec` sur Media Foundation** (23 décembre). `MediaCodecList` liste
`c2.android.aac.decoder` (`audio/mp4a-latm`) et `c2.android.avc.decoder` (`video/avc`), avec
leurs alias OMX et les limites de `media_codecs_google_c2_*.xml` (`CodecCapsLegacyImpl` construit
comme le fait la JNI), quand Windows a les décodeurs AAC et H.264 de Media Foundation
(`media_codec_mf.cpp` : MFT synchrones trouvés par `MFTEnumEx`, `mfplat.dll` chargée à
l'exécution). `MediaCodec` (`framework_media_codec.cpp`, poignées 0x113A) : création par type,
nom ou alias, `configure` (csd-0/csd-1, `is-adts`, `color-format`, `max-input-size`), `start`,
`stop`, `flush`, `reset`, `release` ; tampons d'entrée et de sortie en mémoire native
(`getInputBuffer`, `getOutputBuffer`, `getInputBuffers`, `getOutputBuffers`), `dequeueInputBuffer`,
`queueInputBuffer` (tampons de configuration compris), `dequeueOutputBuffer`
(`INFO_OUTPUT_FORMAT_CHANGED` avant la première sortie, `INFO_OUTPUT_BUFFERS_CHANGED` quand une
image dépasse les tampons), `releaseOutputBuffer`, `getOutputFormat` ; le mode asynchrone
(`setCallback` : `onInputBufferAvailable`, `onOutputBufferAvailable`, `onOutputFormatChanged`,
`onError`). Sorties : PCM 16 bits entrelacé ; images I420 (`COLOR_FormatYUV420Planar`, ou NV12
si l'application demande `COLOR_FormatYUV420SemiPlanar`) de la zone visible. Preuves : test
unitaire `media_*` (7 tests : un son AAC LC de FFmpeg décodé en 10 240 échantillons à 440 Hz, en
accès bruts après l'AudioSpecificConfig et en ADTS ; cinq images H.264 80x60 dont les CRC-32
égalent ceux du décodage de FFmpeg, en I420 et en NV12, après un `flush`) et e2e
`host-media-codec` (`MediaCodecProbe` sur le vrai `MediaCodec` d'Android 17 : liste et
`findDecoderForFormat`, noms et alias, décodage synchrone par index et par tableaux, tampon de
configuration, NV12, mode asynchrone), lancé trois fois. Sans Media Foundation (Windows Server
sans sa fonctionnalité, éditions N ; `AA_NO_MEDIA_FOUNDATION=1` pour le reproduire), la liste n'a
plus que le MP3 (vide avant lui) : les tests le disent et l'e2e est sauté (vérifié). Non
faits : modèle par blocs (`LinearBlock`),
`MediaCrypto`, tunnel (`getOutputImage` : fait le 28 décembre ; la sortie sur une `Surface` est faite, voir « Vidéo sur une `Surface` ») ; HE-AAC non vérifié ; le décodage se fait dans `queueInputBuffer`, sans
le verrou global depuis le 28 décembre ; VP8/VP9, AV1 et HEVC : voir « Vidéos VP8, VP9, AV1… » (le MP3, Vorbis, Opus, le FLAC et le PCM : voir plus bas).

**Conteneurs : `MediaExtractor` sur MP4 et ADTS, l'AAC dans `MediaPlayer`** (23 décembre).
`media_extractor.cpp` reprend `MPEG4Extractor`, `SampleTable`, `AACExtractor` et
`NuMediaExtractor` d'après leurs sources à `android-17.0.0_r1` (récupérées sur
android.googlesource.com), en C++ sans Media Foundation : boîtes `moov` (avant ou après `mdat`),
`tkhd`, `elst` (décalage de départ, montage vide initial, `encoder-delay`/`encoder-padding` de
l'audio), `mdhd`, `stsd` (`avc1`, `hvc1`/`hev1`, `mp4a` ; descriptions sonores QuickTime v1/v2 et
`wave`), `stts`, `ctts`, `stsc`, `stsz`/`stz2`, `stco`/`co64`, `stss` ; formats de piste comme
`convertMetaDataToMessage` les rend (csd-0/csd-1 de l'`avcC` en Annex B, csd-0 de l'`hvcC`,
AudioSpecificConfig de l'`esds`, `profile`/`level`, `aac-profile`, durées en µs, `frame-rate`,
`frame-count`, `max-input-size`, `bitrate` de `btrt` ou de l'`esds`, `display-*`, `sar-*`,
`rotation-degrees`, `language`, `track-id`) ; échantillons H.264/HEVC convertis en Annex B,
drapeaux de synchronisation, recherche de `findSampleAtTime` et `findSyncSampleNear` ; ADTS :
trames sans en-tête, durée de trame arrondie au-dessus, débit 64 000 de l'ESDS reconstitué comme
sur un téléphone. `framework_media_extractor.cpp` (poignées 0x113B) lie les natives d'Android 17 :
`setDataSource` (chemin ou `file://`, descripteur dupliqué avec décalage et longueur bornés au
fichier, `MediaDataSource` lue à `setDataSource` et fermée à `release` ou dès un échec),
`getTrackCount`,
`getTrackFormatNative`, `getFileFormatNative`, `selectTrack`, `unselectTrack`, `seekTo` (trois
modes), `advance`, `readSampleData` (tampons directs et du tas), `getSampleTrackIndex`,
`getSampleTime`, `getSampleSize`, `getSampleFlags`, `getCachedDuration` (-1),
`hasCacheReachedEndOfStream` (vrai), `getMetrics`, avec les exceptions de la JNI. `MediaPlayer` et
`SoundPool` lisent désormais l'AAC (M4A, première piste audio d'un MP4, ADTS) par cet extracteur
et le décodeur AAC de `MediaCodec` (`media_decoder.cpp`). Preuves : 7 tests unitaires
`media_extractor_*`/`media_decoder_aac_files` (formats et échantillons d'un MP4 fait par FFmpeg à
partir des flux de `host-media-codec` sans réencodage, M4A, ADTS, recherche dans les trois modes,
un MP4 muxé par le test pour `co64`, `ctts`, `stz2`, longueurs NAL de 2 octets, `elst` et plusieurs
images clés ; décodage par Media Foundation : première image CRC-32 26f85dc8, 10 240 échantillons)
et e2e sur le vrai framework, chacun lancé trois fois : `host-media-extractor` (sans Media
Foundation : formats, ordre des 15 échantillons des deux pistes, fin du flux, `seekTo`, chemin,
descripteur fermé après `setDataSource` et avec décalage, `MediaDataSource` (fermée à `release`,
ou dès le refus d'un flux H.264 brut), tampon du tas,
exceptions), `host-media-extractor-decode` (`MediaExtractor` → `MediaCodec` comme une
application : première image CRC-32 26f85dc8, égal à `host-media-codec` ; AAC à 440 Hz) et
`process-media-player-aac` (`MediaPlayer` dans le processus de platform-demo : M4A, ADTS et MP4
préparés, lus jusqu'au bout ; 232 ms, et 500 pour le MP4, dont les images durent plus que le son). Avec `AA_NO_MEDIA_FOUNDATION=1`, les deux derniers sont
sautés et `host-media-extractor` passe. Non faits : pistes chiffrées
(`getSampleCryptoInfo` : faux), sources http, `MediaCas`, Vorbis dans MP4, autres entrées
d'échantillons (`samr` et `sawb` faits le 29 décembre ; Opus, FLAC… rendues `application/octet-stream` ; `mp4v`, AV1, VP9 et `colr`
faits le 28 décembre), clés HDR, extracteur MPEG-2 TS.

**MP3 dans `MediaExtractor` et `MediaCodec`** (25 décembre). `media_mp3_extractor.cpp` reprend
`MP3Extractor` (resynchronisation sur quatre trames, balises ID3v2 sautées, tables Xing/Info et VBRI,
délais LAME et `iTunSMPB`) : pas de table d'échantillons, les trames sont trouvées en lisant ; comme
`MP3Source`, `seekTo` ne regarde pas son mode. `media_mp3_decoder.cpp` reprend `C2SoftMp3Dec` puis le
`SkipCutBuffer` de `CCodec` (`c2.android.mp3.decoder`, alias `OMX.google.mp3.decoder`), sur le décodeur
d'AOSP déjà utilisé par `MediaPlayer` : il existe sans Media Foundation, et `libmediandk` y passe aussi.
Preuve : tests `media_mp3_*` et `mediandk_mp3` (positions et durées de `ffprobe` ; 22 050 échantillons,
la sinusoïde d'origine retrouvée à 0,001 échantillon près ; 1 500 fichiers abîmés et 1 500 tampons
hostiles sans plantage), avec et sans Media Foundation, et e2e `host-media-mp3` (vrais
`MediaExtractor`, `MediaCodecList` et `MediaCodec`), lancé trois fois. Non faits : décodeurs des
couches I et II (la piste est annoncée, sans codec). Non vérifiés : un VBRI d'un vrai encodeur (celui des tests est construit à la main), la
comparaison avec un appareil.

**Ogg et WAV dans `MediaExtractor`, Vorbis et PCM dans `MediaCodec`** (26 décembre). `media_ogg_extractor.cpp`
reprend `OggExtractor` (Vorbis et Opus : pages, table de 512 positions, `valid-samples`),
`media_wav_extractor.cpp` reprend `WAVExtractor` (PCM 8 à 32 bits, flottant, `WAVE_FORMAT_EXTENSIBLE`,
sortie 16 bits). `c2.android.vorbis.decoder` (Tremolo) et `c2.android.raw.decoder` ne dépendent pas de Media
Foundation ; `libmediandk` y passe aussi. Preuves : 15 tests unitaires (`media_ogg_*`, `media_vorbis_*`, `media_wav_*`,
`media_raw_decoder`, `media_ogg_wav_ndk`), e2e `host-media-ogg-wav` (22 050 échantillons à 440 Hz, 4 512 et 11 053
pour `Effect_Tick.ogg` et `Alarm_Beep_02.ogg` de l'image, 2 000 pour chacun des cinq codages WAV) et
`process-media-player-ogg-wav` (`MediaPlayer` dans une application : durée, `getTrackInfo`, lecture jusqu'au bout),
trois passages chacun. Non faits : A-law, µ-law et MS-GSM (refusés à
l'ouverture, AOSP les ouvre), `channel-mask` dans le format de sortie, `pcm-encoding` flottant des autres
décodeurs. Non vérifiés : comparaison avec un téléphone, une vraie `.so` qui lit de l'Ogg par `libmediandk`.

**Délais AAC, MP4 fragmenté et FLAC** (26 décembre). `media_gapless.h` reprend `SkipCutBuffer` : le silence de
l'encodeur AAC, donné par la liste d'édition ou `iTunSMPB`, est retiré par `MediaCodec` et `MediaPlayer`.
`media_fragments.cpp` reprend la lecture des `moof` de `MPEG4Extractor` (`trex`, `tfhd`, `trun`, `sidx`) ; comme AOSP, il
ignore `tfdt`, et `seekTo` va au début sans `sidx`. `media_flac_*.cpp` est un décodeur écrit d'après la RFC 9639, derrière
`FLACExtractor` (piste `audio/raw` 16 bits, recherche à l'échantillon exact) et `c2.android.flac.decoder` (16 bits ou
flottant). Preuves : 72 tests unitaires `media`, e2e `host-media-gapless`, `host-media-fragments`, `host-media-flac`,
`process-media-player-mp4` et `process-media-player-flac`, trois passages chacun ; PCM FLAC identique à celui de FFmpeg.
Non faits : fragments chiffrés, FLAC dans Ogg et MP4. Non vérifié : comparaison avec un appareil.

**Délai LAME, Opus, Matroska et WebM** (27 décembre). `MediaPlayer` et `SoundPool` retirent le délai et le remplissage
LAME d'un MP3. Une trame FLAC abîmée se comporte comme avec libFLAC 1.5. `c2.android.opus.decoder` reprend `C2SoftOpusDec`
sur la libopus d'AOSP (`runtime/third_party/libopus`). `media_matroska*.cpp` reprend `MatroskaExtractor` (pistes, formats,
`Cues`, durée, HDR), avec une analyse EBML écrite d'après les RFC 8794 et 9559. VP8, VP9, HEVC et AV1 sont décrits ;
leurs décodeurs sont venus le lendemain (voir plus bas). Preuves : 93 tests unitaires `media`, dont 14 510 fichiers
Matroska coupés ou abîmés ouverts, e2e `process-media-player-mp3`, `host-media-matroska` et
`process-media-player-matroska`, trois passages chacun. Non faits : pistes chiffrées, FLAC dans Ogg et MP4, MPEG-2 TS.
Non vérifié : comparaison avec un appareil, comportement exact de libwebm sur un fichier abîmé.

**Vidéos VP8, VP9, AV1, HEVC, MPEG-4 et H.263** (28 décembre). Six composants d'Android 17, sur les bibliothèques
d'AOSP à `android-17.0.0_r1`, sans modification de leurs sources (empreintes SHA-256 et licences dans
`runtime/third_party/`) : libvpx 1.15.2, dav1d 1.5.3, libhevc 1.7.0 et m4v_h263. Chaque décodeur suit son `C2Soft*Dec` :
configuration, ordre et heure des images, changement de taille, erreurs, fin du flux, `flush`. Sortie en I420 ou NV12 ;
10 bits, monochrome, 4:2:2 et 4:4:4 y sont ramenés. Pistes MP4 `av01`, `vp09`, `mp4v` et `s263`, avec `colr`. Ils servent
`MediaCodec` (tampons, `Image`, `Surface`), `AMediaCodec`, `MediaPlayer`, `VideoView` et `MediaMetadataRetriever`. Un
décodage ne tient plus le verrou global.

Vitesse en 1080p (Ryzen 5 7535HS, clips de 5 s), par notre décodeur : VP8 61 images/s, VP9 265, AV1 188, HEVC 215.
VP8 n'utilise pas ses fonctions rapides, écrites en assembleur (nasm absent) : pire image 39 ms.

Preuves : 11 tests unitaires `media_video_*`, relancés sans AVX2 puis en C seul (`unit-video-0x3f`, `unit-video-0`). VP8,
VP9, AV1 et HEVC donnent les octets de FFmpeg ; MPEG-4 et H.263 s'en écartent de 1 au plus, l'arrondi de la transformée
inverse étant libre. Sur le vrai framework, trois fois chacun : `host-media-video`, `process-video-codecs` (six
`SurfaceView`), `process-video-view-{vp8,vp9,av1,hevc,mpeg4,h263}`, `process-native-media`, `-arm64`.

Le niveau 6 du profil simple, le plus haut que déclare `c2.android.mpeg4.decoder`, s'arrête à 1280x720 : `MediaCodecList` ne
propose donc aucun décodeur pour du MPEG-4 en 1080p.

Non faits : sortie P010 et métadonnées HDR, MPEG-4 à images B (Android ne le décode pas non plus). Non
vérifié : comparaison avec un appareil ; son d'un WebM écouté à l'oreille.

**Le microphone** (28 décembre). Un moteur d'enregistrement par processus (le `RecordThread` d'AudioFlinger), ouvert au
premier enregistrement et fermé avec le dernier, sur WASAPI en mode partagé. `AudioRecord` (formats PCM, lectures
bloquantes ou non, repères, horodatage), et pour le code natif AAudio et OpenSL ES en entrée. `media.audio_policy` exige
`RECORD_AUDIO` et rend muette, cinq secondes après, une application qui a quitté l'écran, sauf avec un service au premier
plan de type microphone. `AudioService` : enregistrements actifs, écouteurs, micro coupé. Le micro n'est annoncé que
s'il y en a un. Un enregistrement est muet tant que la politique ne l'a pas accordé. Preuves : 10 tests unitaires sur la
capture, 13 sur AAudio et OpenSL ES, 2 sur le moteur ; e2e `process-record`, `process-native-record`, `-arm64`. Non faits : effets de capture, historique partagé, direction du
micro, entrée rapide (MMAP), choix de l'appareil, `AcquireJavaProxy`. **Non vérifié : le vrai micro du PC** ; les tests
lisent une sinusoïde de 1000 Hz (`AA_HOST_MICROPHONE`).

**La position** (29 décembre). Une source par appareil (`host_location`), dans un fil à elle : `Windows.Devices.Geolocation`,
ouverte à la première demande et fermée avec la dernière. Au-dessus, le `LocationProviderManager` d'AOSP : fournisseurs
`gps`, `network`, `fused` et `passive`, dernière position, `getCurrentLocation`, mises à jour par écouteur ou
`PendingIntent`, fournisseurs de test, position précise ou approchée (`LocationFudger` : décalage au hasard et grille de
2 km), permission et opération vérifiées à chaque livraison. Derrière un autre écran, plus rien après cinq secondes, sauf
service au premier plan de type `location` ou `ACCESS_BACKGROUND_LOCATION` (une position par demi-heure). Un client mort
ou privé de sa permission n'est plus servi. `navigator.geolocation` d'une page passe par `WebChromeClient` et le
`LocationManager` de l'application : WebView2 ne lit jamais la position. Sans service de position sur le PC, la fonction
n'est pas annoncée. Preuves : 8 tests unitaires sur la source ; 12 e2e (`host-location`, `process-location*`,
`process-settings-location`, `process-webview-location`, `process-gms-location`), trois fois chacun.
**Non vérifié : la vraie position du PC**, qu'aucun test ne lit (à la main : `tools/dev/try-location.sh`). Un défaut corrigé le
1er janvier : GCC supprimait de la source Windows la demande d'accès (`Geolocator.RequestAccessAsync`) et sa suite, des interfaces COM
étant déclarées dans un espace de noms anonyme ; un essai fait avant est à refaire. Le vrai GmsCore
ne donne rien à une application qui n'a que la position approchée, tant qu'aucune position précise n'a été lue. Non faits :
satellites et NMEA, géorepérage, géocodeur, altitude au-dessus de la mer, dérogations d'urgence, économiseur de batterie,
cellules S2 du brouillage, `navigator.permissions` d'une page.

**Les permissions d'URI gardées** (29 décembre). Le service `uri_grants` : `takePersistableUriPermission` et
`releasePersistableUriPermission`, listes des permissions reçues et données, 512 au plus par uid, gardées dans
`/data/system/urigrants.xml` au-delà des redémarrages. Sans lui, `android.process.media` plantait à son premier démarrage.
E2e `process-uri-grants` puis `process-uri-grants-restart`. Non essayé : ce que seul le système demande
(`getGrantedUriPermissions`, `clearGrantedUriPermissions`). Limite connue : au premier démarrage, Fichiers s'ouvre sur
Récents ou sur Téléchargements selon la charge du PC (il choisit deux fois sa racine) ; comparé à aucun vrai téléphone.

**Le service des sondes** (29 décembre). `aa.launcher`, par où une sonde accorde une permission, répondait à toute
application lancée dans son processus, qui pouvait donc se passer du dialogue. Il ne répond plus qu'avec `--probe`
(e2e `process-location-window*` : l'application essaie d'abord, et le dialogue vient quand même).

**Opérations des permissions et premier plan** (28 décembre). Le mode d'une opération suit sa permission : ignoré sans
elle, « au premier plan » sans la permission d'arrière-plan. Une activité visible donne tout, un service au premier plan
ce que ses types déclarent, et ce qui est perdu compte encore cinq secondes. `isOperationActive`, écouteurs de modes et
`permission_checker` suivent. Preuves : e2e `process-app-ops` et `host-services`, trois fois chacun. Restent : écouteurs
d'opérations actives et notées, capacités reçues par une liaison ; `ActivityManager` dit toujours tous les processus au
premier plan.

**Vignettes et étiquettes des fichiers : `MediaMetadataRetriever`** (28 décembre). La classe n'avait aucun code natif : ni
vignette d'une vidéo, ni titre ou pochette d'une chanson. `media_retriever.cpp` reprend `StagefrightMetadataRetriever` et
`FrameDecoder` : clés, pochette, image par heure (les quatre options) ou par numéro, à l'échelle, tournée comme le fichier
le dit, en `ARGB_8888` ou `RGB_565` ; `ThumbnailUtils` marche au-dessus. Les étiquettes suivent `ID3.cpp` (`media_id3.cpp`,
versions 1, 2.2, 2.3 et 2.4) et `MPEG4Extractor` (`media_mp4_tags.cpp`). Un vieux texte en cyrillique, japonais ou chinois
est reconnu comme par `CharacterEncodingDetector` (`media_tag_encoding.cpp`), avec l'ICU de Windows. Preuves : 8 tests
unitaires, dont des fichiers abîmés, et e2e `process-media-retriever` dans une vraie application, trois passages. Non
faits : vidéos autres que H.264, http, HEIF, images de 10 bits, sous-titres 3GPP, cas du thaï dans le détecteur. Non
vérifié : comparaison avec un appareil.

**Images lues par l'application : `ImageReader`** (28 décembre). Ce qu'un Canvas, OpenGL ES ou un décodeur dessine dans sa
surface revient en images : RGBA, RGB_565, YUV_420_888, YV12 ou `PRIVATE`, avec leurs plans, leur `HardwareBuffer`, la
limite d'images prises et l'image détachée. La file est la même que celle d'`AImageReader` (`image_queue.cpp`). Preuve :
e2e `host-image-reader`, trois passages. Le JPEG vient de la caméra. Non faits : RAW et profondeur, les barrières.

**Images écrites par l'application : `ImageWriter`** (28 décembre). L'application remplit des tampons et les envoie dans
une surface. Un `ImageReader` du même format reçoit le tampon lui-même, sans copie, et le rend à l'écrivain quand il a
fini ; une image passe aussi d'un lecteur à un autre écrivain. Une `SurfaceTexture` et une fenêtre reçoivent des pixels,
cadre découpé. Preuve : e2e `host-image-writer`, `process-surface-texture` et `process-surface-control`, trois passages
chacune. Non faits : les barrières, l'attente de l'heure d'une image pour une fenêtre, `GraphicBuffer`.

**Écriture de MP4 : `MediaMuxer` et `AMediaMuxer`** (28 décembre). Couper, tourner ou recopier une vidéo sans la réencoder.
`media_muxer.cpp` reprend `MPEG4Writer` : index placé avant les données quand il y tient, morceaux d'une seconde, temps de
décodage refaits, listes de montage, orientation et lieu ; H.264, HEVC, AV1, MPEG-4, H.263, AAC, AMR et métadonnées.
Preuves : 8 tests unitaires et e2e `host-media-muxer`, trois passages (mêmes échantillons que l'original) ; à la main,
`ffprobe` lit les fichiers et FFmpeg décode la copie en images et en sons identiques à l'original. Non faits : WebM, Ogg,
images HEIF, Dolby Vision, APV, HDR statique, ajout à un fichier existant. Non vérifié : une vraie application de montage.

**L'AMR, enregistré et rejoué** (29 décembre). La copie d'opencore-amr d'AOSP (`runtime/third_party/opencore-amr`, Apache 2.0) donne
`c2.android.amrnb.decoder`, `c2.android.amrwb.decoder` et `c2.android.amrnb.encoder`, avec la conduite de `C2SoftAmrDec` et de
`C2SoftAmrNbEnc`, sans Media Foundation. `MediaExtractor` lit les fichiers `.amr` et `.awb` (`AMRExtractor`) et les pistes `samr` et
`sawb` de MP4 et 3GPP. Un `MediaRecorder` sans réglage enregistre de l'AMR NB à 12200 bit/s en 3GPP ; il écrit aussi des `.amr`
(`AMRWriter`), avec leurs limites de durée et de taille. Preuves : 13 tests unitaires `media_amr`, 10 `media_recorder` ; e2e
`host-media-amr` (huit débits par `MediaCodec`, écrits par `MediaMuxer` et relus), `process-media-player-amr`,
`process-media-recorder-amr` (chaque enregistrement rejoué par `MediaPlayer` jusqu'au bout), `process-native-media` et `-arm64`
(`AMediaCodec`), trois passages chacun. En bande étroite, les échantillons décodés et les 12 premières trames encodées sont ceux de
libopencore_amrnb dans FFmpeg.
Limites : pas d'encodeur AMR WB (une autre bibliothèque, VisualOn, non approuvée) : il n'est pas annoncé, et `MediaRecorder` échoue à
`start`. **En large bande, la copie d'AOSP ne rend pas les mêmes échantillons que libopencore_amrwb de FFmpeg** (388 d'écart au plus
sur un sinus d'amplitude 4096 ; son rapport signal sur bruit est de 0,1 à 0,35 dB plus bas) ; le résultat ne dépend ni du
compilateur ni de l'optimisation. Non vérifiés : la comparaison avec un téléphone, le vrai micro.

**Les capteurs et le vibreur** (1er janvier). **La source** (`host_sensors.{h,cpp}`, `host_sensors_windows.cpp`) : l'accéléromètre, le
gyromètre, le magnétomètre, la lumière et l'orientation (vecteur de rotation) de `Windows.Devices.Sensors`, ou ce que choisit
`AA_HOST_SENSORS` : `none`, ou des capteurs simulés (`accelerometer=0,0,9.81 light=250@1500:40`). **Absente, la variable laisse lire les
vrais capteurs du PC** ; `run_check.cmake` et `unit` la mettent à `none`. Sans capteur, la liste est vide. La source Windows est
adaptée d'un code existant, avec l'accord de son auteur.
- `SensorManager` (`framework_sensors.cpp`) : chaque processus échantillonne sur un fil ce que ses files ont activé, selon les
  règles de `SensorService` : périodes bornées, premier événement d'un capteur « on-change », vidage, erreurs. Le service
  `sensorservice` dit si l'application est visible et si elle est limitée à 200 Hz (Android 12 ou plus, sans
  `HIGH_SAMPLING_RATE_SENSORS`). Derrière un autre écran, aucun événement. `hasSystemFeature` annonce ce qui est là.
- `ASensorManager` (`native_sensors.cpp`) : le même moteur, avec une file dont un `ALooper` surveille le descripteur, en x86_64 et
  en arm64.
- `vibrator_manager` répond comme un téléphone sans vibreur : `hasVibrator()` est faux, `vibrate` n'a pas d'effet avec la
  permission `VIBRATE` et lève `SecurityException` sans elle.

Preuves : 8 tests unitaires `host_sensors`, 2 `native_sensors` ; e2e `process-sensors`, `process-sensors-none`,
`process-native-sensors`, `-arm64`, `process-vibrator`, `process-vibrator-refused`, trois passages chacun. **Non vérifié : les vrais
capteurs d'un PC** (`tools/dev/try-sensors.sh`, par le propriétaire, sur un portable ou une tablette). Écarts : en arrière-plan
les événements s'arrêtent tout de suite (Android attend environ une minute) ; chaque client a sa cadence. Non faits : capteurs
fusionnés (gravité, accélération linéaire), proximité, pas, pression, canaux directs, axes corrigés quand l'écran du PC est
tourné, rotation de l'écran par l'accéléromètre. Un jeu qui exige un accéléromètre n'en trouve pas sur un PC fixe.

**La caméra** (29 décembre). **La source** (`host_camera.{h,cpp}`, `host_camera_windows.cpp`) : une webcam par Media Foundation (`IMFSourceReader`), ou ce que
choisit `AA_HOST_CAMERA` : `none`, ou `pattern [back|front] [LxH]` (quatre couleurs et un carré blanc), avec des pannes
(`unplug=`, `busy=`, `deny`). **Absente, la variable laisse prendre la vraie webcam** ; `run_check.cmake` et les tests unitaires la
mettent à `none`. La source n'est ouverte qu'à la première demande d'image, et fermée une demi-seconde après la dernière, ou
avec l'appareil, à l'échec, à la perte du premier plan ou de la permission, à la mort du processus.

**Le service `media.camera`** (`services/CameraService.java`, dans `system_server`) : une caméra de niveau `LIMITED`, permission et
opération `CAMERA`, premier plan exigé, éviction par priorité, disponibilités, `TorchCallback` sans lampe. `CameraMetadataNative`
est natif (`camera_metadata.{h,cpp}`), ses tailles vérifiées à la lecture d'un `Parcel`.

**`Camera2`** (`CameraDevice.java`, `framework_camera.cpp`) : les images sont faites dans le processus de l'application, où sont ses
surfaces, sous un bail du service. Aperçu, rafale, photo ; sorties `SurfaceTexture`, `SurfaceView`, `ImageReader` YUV et JPEG
(Exif, orientation, vignette, position), surfaces d'encodeur ; zoom, rotation du capteur, erreurs.

**L'ancienne `Camera`** (`LegacyCamera.java`, `LegacyParameters.java`) et **`MediaRecorder` avec `VideoSource.CAMERA`** et
`CamcorderProfile` : aperçu, `PreviewCallback` en NV21 et YV12, `takePicture`, film, accéléré.

**`libcamera2ndk`** (`camera2ndk_metadata.cpp`, `camera2ndk_native.cpp`, `NativeCamera.java`) : tous les noms de
`libcamera2ndk.map.txt`, sur le même `CameraDevice` ; `AImageReader` donne les JPEG. En x86_64 et en arm64.

Preuves : tests unitaires `host_camera`, `camera_metadata`, `camera_pictures`, `camera2ndk` ; e2e sur le vrai framework
`process-camera-{none,service,capture,window-*,unplugged,busy,denied,access,two-apps,demo,legacy*,film}` et
`process-native-camera`, `-arm64`, chacun trois fois.
Campagne complète du 29 décembre : 300 suites sur 300 (1176 s), `net-gmscore-fcm` et `process-crash` compris.

**Non vérifié : la vraie webcam.** Son code est écrit et compilé, il n'a jamais été exécuté : `tools/dev/try-camera.sh` est à lancer
par le propriétaire.

Limites : une seule caméra ; un branchement à chaud n'est vu que quand le service est interrogé ; focale, ouverture et taille du
capteur supposées ; ni RAW, ni retraitement, ni sessions partagées entre applications ou hors ligne ; l'interrupteur « accès à
l'appareil photo » du système n'est pas suivi ; ancienne `Camera` sans son d'obturateur, sans visages, sans
`setPreviewCallbackSurface` ; `TextureView` non éprouvée.

**Les encodeurs : `MediaCodec` et `AMediaCodec`** (29 décembre). `media_encoder.cpp` donne l'AAC LC, le H.264 et le HEVC de
Media Foundation (le HEVC là où son extension est installée), sous les noms et avec la conduite de `C2SoftAacEnc`,
`C2SoftAvcEnc` et `C2SoftHevcEnc`. Un encodeur est essayé une fois avant d'être annoncé ; absent, il n'est ni dans
`MediaCodecList` ni créé. Débit constant ou variable, changé en route ; image clé à la demande ; configuration et
horodatages ; modes synchrone et asynchrone ; images en I420, NV12 ou `getInputImage`, ou surface d'entrée dessinée par
`Canvas`, OpenGL ou `ANativeWindow`, persistante ou non. Preuves : 13 tests unitaires et e2e `host-media-encoder`, `-hevc`,
`-gl`, `process-native-encode`, `-arm64`, trois passages chacune : ce qui est encodé est écrit, relu, décodé et comparé.
AMR NB : voir « L'AMR ». Non faits : AMR WB, HE-AAC, Opus, Vorbis, FLAC, VP8, VP9 et AV1 ; AAC à 8000 et 12000 Hz ; images de moins de 34 pixels de
côté, HEVC au-delà de 512x512 (la limite du composant d'AOSP) ; couleurs dans le flux H.264. Non vérifié : un PC sans
l'extension HEVC.

**L'enregistrement : `MediaRecorder`** (29 décembre). Son seul (M4A, 3GPP, ADTS, aussi dans un tube) et
`VideoSource.SURFACE`, avec ou sans son : états et exceptions d'Android, pause et reprise, durée et taille maximales, fichier
suivant, `getMaxAmplitude`, orientation, lieu. Le micro passe par la politique audio, comme pour `AudioRecord` : permission,
opération, silence en arrière-plan. Preuves : 8 tests unitaires et e2e `process-media-recorder` et
`process-media-recorder-window` (un film enregistré puis rejoué par `VideoView`, cinq sondes de pixels), trois passages.
Limites : l'AMR WB échoue à `start` (pas d'encodeur ; l'AMR NB, réglage par défaut, marche : voir « L'AMR ») ; ni WebM, ni Ogg, ni MPEG-2 TS ; `VideoSource.CAMERA` est décrit avec la caméra ; l'enregistreur vit
dans le processus de l'application, qui, tuée pendant la prise, laisse un MP4 sans index ; `FileObserver` ne voit pas ces
écritures. Non vérifiés : le vrai micro, l'accéléré et le ralenti, le micro rendu quand le processus meurt pendant une prise.

**Pixels d'une vidéo décodée : `MediaCodec.getOutputImage`** (28 décembre). L'image a ses trois plans dans le tampon de
sortie, en I420 et en NV12. Preuve : e2e `host-media-codec`, trois passages, somme CRC-32 de FFmpeg (26f85dc8) dans les deux.

**Sons du téléphone : `ToneGenerator`** (28 décembre). Touches du clavier, tonalités, bips et sonneries d'attente :
`tone_generator.cpp` reprend l'automate et le calcul d'`android::ToneGenerator`, avec les 131 sons d'AOSP et leurs
variantes de 11 pays. Preuves : le programme d'AOSP compilé à part donne les mêmes échantillons sur 3705 cas (sons,
durées, pays, tailles de tampon, un son lancé pendant un autre) ; la somme de contrôle de 130 sons est dans
`test_tone_generator.cpp` ; e2e `host-tone-generator`, quatre passages identiques. Non vérifié : à l'oreille.

**Son des bibliothèques natives : OpenSL ES et AAudio** (25 décembre). `libOpenSLES.so` (56 symboles) et
`libaaudio.so` (89) sont complètes à l'édition de liens : 0 absent selon `tools/dev/ndk_coverage.py`, pour les `.so`
x86_64 et arm64. OpenSL ES suit wilhelm : un lecteur sur file de tampons PCM (8 à 32 bits et flottant, 1 à 8 canaux,
8 à 192 kHz), ses états, sa position, son marqueur, son volume et sa configuration. AAudio suit le chemin
« legacy » de libaaudio : `write`, rappels entier, partiel et par blocs, états, compteurs, horodatage. Les deux jouent
sur `opensles_track.{h,cpp}` (`ClientTrack`), l'`AudioTrack` du code natif, dans le même mélangeur que
Java. Preuves : 7 tests unitaires `opensles_*` et 8 `aaudio_*`, sur les échantillons que le mélangeur a rendus ; e2e
`process-native-sound` et `-arm64` (trois passages chacun) : trois pistes de 12 000 trames, mêmes sommes de contrôle
dans les deux architectures. Non faits : enregistrement, effets, sources URI et descripteur, MMAP, flux
déportés et compressés, vitesse différente de la hauteur, liste des périphériques, rappels de déconnexion. Une seule
différence voulue : un lecteur OpenSL ES peut se détruire depuis son propre rappel (Android s'y bloque). **Non
vérifiés** : l'écoute sur une vraie sortie (les échantillons seulement), un vrai jeu ou moteur (Oboe, FMOD), les
coefficients de réduction de plus de deux canaux (valeurs usuelles, non comparées à `audio_utils`).

**La libc, suite** (25 au 27 décembre). Une bibliothèque dont un seul symbole manque ne se charge pas ; `ndk_coverage.py`
ne compte plus aucun symbole absent de `libc` sur 1454, contre 778 le 25 décembre au matin (`libm` : 0 sur 286).
- Caractères larges avec état, `iconv`, et `stdio` refait d'après bionic : tampons, `ungetc`, `freopen`, `funopen`,
  `fmemopen`, `open_memstream` ; `printf` et `scanf` d'un seul code pour `char` et `wchar_t`, `long double`
  en binaire128 (il était réduit à un `double`), `%a`, « `%n$` », `%w`. Quatre millions de formats au hasard
  comparés à MinGW et à libquadmath : aucune différence, hors « `% u` », où MinGW écrit une espace que le C interdit.
- Heure locale d'après le tzcode de bionic (elle était toujours UTC) : zones du tzdata de l'image ou écrites en
  toutes lettres, `mktime` aux changements d'heure, `strftime`, `strptime`. Les 597 zones comparées au module
  `zoneinfo` de Python à 238 800 dates au hasard : aucune différence, et autant d'allers et retours par `mktime_z`.
- Fils (26 décembre) : attentes à durée limitée sur les deux horloges, barrières, verrous tournants, `threads.h`. Une
  attente pouvait finir 1 ms trop tôt, et « les écrivains d'abord » d'un verrou de lecture était ignoré.
- Recherche, hasard, `getopt_long`, environnement, noms et anciennes fonctions des signaux, `sysinfo`, identités
  (26 décembre). `sigsuspend` ne revenait jamais quand le signal venait d'un autre fil ; `getenv` ne voyait pas un
  `environ` remplacé. Non faits : les gestionnaires sur la pile de `sigaltstack`.
- Utilisateurs et groupes d'Android (26 décembre), qui servent aussi `android.system.Os`.
- Fichiers (26 décembre) : fonctions relatives à un répertoire (`openat`…, `renameat2`, `statx`), attributs étendus, FIFO,
  `preadv` et `pwritev`, `copy_file_range`, `flock`, `close_range`, répertoires, `fts`, `ftw`, `glob`, terminaux.
  « Fermé à l'exec » (`FD_CLOEXEC`) est un vrai drapeau, en natif comme par `Os.fcntlInt` : il était toujours annoncé.
- Attentes (26 décembre) : `poll`, `select` et `epoll_wait` ne rendaient jamais EINTR quand un signal venait d'un autre
  fil ; c'est fait, avec le masque de `ppoll`, `pselect`, `epoll_pwait` et `epoll_pwait2`.
- **Un signal atteint un fil endormi** (1er janvier). Un fil bloqué dans un verrou, une condition, un sémaphore, un futex ou
  `pthread_join` ne voyait un signal qu'à la fin de son attente. Or le ramasse-miettes d'Unity
  (Boehm, IL2CPP) et les machines virtuelles embarquées (mono, Hermes) arrêtent ainsi tous les fils : l'application restait
  figée. L'émetteur réveille maintenant le fil ; le gestionnaire tourne, puis l'attente reprend, ou rend EINTR là où Linux le
  fait (sémaphore à partir du niveau d'API 24, futex). Tests `bionic_whole_signals` et `arm64_whole_signals` : cent
  arrêts de tous les fils sur six sortes d'attente ; ils échouent sans la correction. Limite : un fil attaché à Java qui
  attend dans le runtime (`Object.wait`, `park`) ne prend un signal qu'à la fin de son attente.
- Minuteries et signaux (26 décembre) : `timer_create` (signal, fil ou rien ; horloges de temps processeur comprises),
  `setitimer`, `alarm`, `signalfd`, signaux temps réel mis en file avec leur valeur. Une attente (`nanosleep`, `usleep`,
  `sleep`) finit quand un gestionnaire a tourné ; un nouveau fil commence avec le masque de signaux de son créateur (il
  partait toujours sans signal bloqué). Appels du noyau : `mincore`, `mlockall`, `sbrk`, `process_vm_readv`,
  `sched_getattr`, `capget`, `unshare`… ; ceux de l'administrateur rendent EPERM, les IPC de System V ENOSYS (absentes du
  noyau d'Android). Tests `bionic_whole_signals` et `arm64_whole_signals`, le même code en x86_64 et en arm64. Écarts :
  sous le filtre seccomp d'un téléphone, `chroot`, `reboot` et dix autres finissent l'application (SIGSYS) au lieu
  de rendre EPERM ; le temps processeur avance par ticks de Windows (15,6 ms).
- Une bibliothèque arm64 qui donnait à la libc une fonction de la libc (`qsort(…, strcmp)`,
  `pthread_key_create(&k, free)`) plantait : corrigé le 26 décembre.
- Processus enfants (27 décembre) : `posix_spawn` avec ses actions sur les descripteurs et ses attributs, `wait`, `waitpid`,
  `wait4`, `waitid`, `SIGCHLD`, `pidfd_open`. Un enfant est un programme natif de l'application, dans un processus Windows
  à lui. La famille `exec` remplace un programme lancé par `elf-exec`, sous un autre numéro de processus ; dans une
  application, elle échoue. `fork` et `popen` rendent ENOSYS et `system` 127 : il n'y a pas de shell.
- Résolveur DNS (27 décembre) : le code de bionic lui-même (`third_party/bionic-dns` : `res_*`, `ns_*`, `dn_*`), sur les
  sockets de l'application. Comme sur un téléphone, `res_query` ne connaît aucun serveur ; `gethostbyname` et les siens
  passent par le système et par le fichier `hosts` de l'image. Le 28 décembre : `res_nsend` abandonnait parfois une question
  trop tôt, car il lit des paramètres que seul le mode de compilation d'Android met à zéro ; même option ici.
- Sockets (27 décembre) : une connexion à 0.0.0.0 mène à la machine même, un port sous 1024 est refusé (EACCES), en natif
  comme en Java ; un port UDP qu'un programme de Windows tient sur une seule adresse aussi (EADDRINUSE, 28 décembre) ;
  un datagramme refusé rend ECONNREFUSED ; `sendmmsg`, `recvmmsg`, et `inotify`, que `poll` et `epoll` attendent.
- Dérouleur (27 décembre) : `_Unwind_*` et `backtrace` lisent les tables `.eh_frame` des bibliothèques, dans les deux
  architectures : exceptions C++ en deux phases, relancées ou forcées. C'étaient des fonctions vides. Limite : une
  exception ne traverse pas une fonction de l'hôte (un comparateur de `qsort` qui lance vers son appelant finit par
  `std::terminate`).
- `longjmp` en arm64 (27 décembre) : quitter une fonction que la libc a appelée (comparateur de `qsort`, gestionnaire de
  signal) continuait dans le mauvais traducteur et finissait le processus. Le masque de signaux de `sigsetjmp`, ignoré en
  arm64, est rendu.
- `libz` (27 décembre) : tout ce que le NDK offre. Copie d'un flux en cours, dictionnaires relus, en-têtes gzip lus et
  écrits (`inflateGetHeader`, `deflateSetHeader`), reprise après des données abîmées (`inflateSync`), `inflateBack`,
  sommes de contrôle combinées. Tests `bionic_zlib_copies_headers_and_details` et `arm64_zlib_scanf_and_regex`.
- Résolveurs IFUNC (27 décembre) : une bibliothèque qui choisit ses fonctions selon le processeur plantait au chargement
  dans les deux architectures. Tests `elf_runs_ifunc_resolvers` et `arm64_runs_ifunc_resolvers`.
- Éditeur de liens (27 décembre) : les règles de celui d'Android. Une bibliothèque et ses dépendances sont chargées puis liées
  ensemble : une dépendance peut utiliser une fonction de son utilisateur, deux bibliothèques peuvent dépendre l'une de
  l'autre, la première définition l'emporte pour toutes. Versions de symboles, `DT_SYMBOLIC`, bibliothèques globales. Une
  bibliothèque est reconnue à son fichier : deux du même nom dans deux dossiers sont distinctes. Une bibliothèque refusée ne
  reste plus à moitié chargée. Tests `elf_links_libraries_together` et `arm64_links_libraries_together`. Pas encore : un
  espace de noms par chargeur de classes.
- `libdl` (27 décembre) : tout ce que le NDK offre. `dlsym` cherche comme bionic (`RTLD_DEFAULT` et `RTLD_NEXT` selon la
  bibliothèque qui appelle, `dlvsym`, ancienne règle avant l'API 23), `android_dlopen_ext` charge depuis un descripteur, au
  milieu d'un fichier, depuis un `memfd` ou dans une mémoire réservée, et les messages de `dlerror` sont ceux d'Android.
  Tests `bionic_dynamic_libraries` et `arm64_dynamic_libraries`. `dlclose` ne décharge rien ; les pages RELRO sont écrites
  dans le fichier demandé mais pas partagées entre processus.
- Vitesse du code arm64 (27 décembre) : le code traduit accède directement à la mémoire, et les atomiques ne passent plus par
  un verrou commun à tous les fils. Sur un petit programme de mesure, avant et après la journée : un million d'additions
  atomiques, 1194 puis 6,7 ms ; copie de mémoire, 24,6 puis 7,2 ms ; appels récursifs, 43,0 puis 17,8 ms ; NEON, 35,9 puis
  14,1 ms. Le calcul pur ne change pas (66 ms). Pas mesuré sur un vrai jeu. Limite : une paire LDXR/STXR ne voit pas qu'un
  autre fil a changé puis remis la même valeur entre-temps. Test `arm64_atomics_and_host_pointers`.
- Contrôle du flot (CFI) entre bibliothèques (27 décembre) : une bibliothèque compilée avec `-fsanitize=cfi` et
  `-fsanitize-cfi-cross-dso` vérifie ses appels par pointeur, et une fonction du mauvais type arrête l'application. Mêmes
  tests, sur une bibliothèque faite par clang.
- Numéros d'inode (27 décembre) : ils viennent du fichier et non plus de son nom. Avant, un fichier remplacé gardait le sien
  et un fichier renommé en changeait. Un `memfd` grandit maintenant par `write` et `ftruncate`, même déjà projeté (jusqu'à
  256 Mo). Tests `vfs_unlink_and_rename_of_open_files`, `vfs_memory_file_grows` et `bionic_shared_memory`.
- `liblog` (27 décembre) : tout ce que le NDK offre. Le journal qu'une application installe reçoit toutes ses lignes natives,
  `__android_log_assert` passe par sa fonction d'arrêt, les propriétés `log.tag` et la priorité minimale décident aussi
  bien pour le natif que pour `android.util.Log`. Les lignes de Java ne passent pas par le journal de l'application.
- Attente interrompue (27 décembre) : `waitpid`, `waitid` et `poll` pouvaient rendre EINTR alors que ce qu'ils attendaient
  venait d'arriver (la fin d'un enfant et son SIGCHLD). Ils regardent une dernière fois, comme le noyau.
- Fautes du code arm64 (27 décembre) : une mauvaise adresse, une page protégée, une instruction refusée, un atomique mal
  aligné ou un débordement de pile deviennent le signal de Linux, avec les registres exacts et la trame qu'un
  gestionnaire peut lire et modifier (`si_addr`, `ucontext_t`, `sigaltstack`). Avant, le processus finissait. Sans
  gestionnaire, il finit encore, avec les lignes de `debuggerd` et la place dans la bibliothèque. Une faute dans une
  fonction de l'hôte (`memcpy(NULL, …)`) n'est pas un signal.
- Code que l'application génère elle-même en arm64 (27 décembre) : la mémoire rendue exécutable par `mmap` ou `mprotect`
  était lancée comme du code x86_64 et plantait. Elle passe par le traducteur, y compris écrite par une vue de `memfd` et
  exécutée par une autre ; un saut dans une page de données est refusé.
- Appels système directs (27 décembre) : `syscall()` et l'instruction `svc #0` d'un code arm64 passent par une même table,
  avec les numéros de chaque architecture ; avant, trois étaient connus en x86_64 et douze en arm64. Rendent ENOSYS : `clone`, `getdents64`, la
  fin d'un seul fil, les minuteries du noyau. L'instruction `syscall` écrite dans du code x86_64 n'est pas interceptée.
- Détails de plantage, `malloc_iterate`, `malloc_info`, propriétés parcourues ou attendues, `mntent`, `utmp` (27 décembre).

Preuves : tests `bionic_whole_libc`, `_stdio`, `_time`, `_threads`, `_misc`, `_users`, `_files`, `_signals`,
`bionic_child_processes`, `bionic_dns_and_hosts`, `bionic_platform_functions`, `bionic_unwinder` et les mêmes en `arm64_*`, sur
du C compilé pour Android x86_64 et arm64 ; `arm64_faults` (dix fonctions de `arm64_faults.c`) et
`bionic_shared_memory_holds_code` ; e2e `host-exec` et `host-exec-arm64` (enfants, `exec`, faute), `host-net` ; e2e `process-native-lib` et `-arm64` (trois passages) : dans une vraie
application, une FIFO entre deux fils, `glob` et `nftw` sur l'image. `popen` échoue avec ENOSYS (pas de shell).
Limites des fichiers : ni date d'accès, ni fraction de seconde, ni droit d'exécution (`access(X_OK)` accepte tout) ;
propriétaire fixe ; les verrous de `fcntl` sont toujours accordés ; aucun terminal (`openpty` échoue).

**Plantage d'une application** (25 décembre). Une exception que rien n'attrape ne terminait que son fil.
`RuntimeInit.commonInit` est maintenant appelé avant tout `main`, comme par zygote, et la fin d'un fil passe par
`Thread.dispatchUncaughtException` comme dans ART : « FATAL EXCEPTION » au journal, puis le gestionnaire par défaut
prévient `IActivityManager.handleApplicationCrash` et tue le processus. `ActivityTaskService` retire
l'activité fautive et relance celle d'en dessous dans un nouveau processus, avec l'état qu'elle avait enregistré
(`onSaveInstanceState`), les résultats et les intentions arrivés entre-temps. `anyandroid exec` finit avec le code 1
quand le plantage vide la pile. Preuves : e2e `process-crash`, `-single-process`, `-on-resume`,
`-second-screen` et `-state`, trois passages chacun. Non faits : le dialogue d'une application qui plante sans cesse,
les processus « mauvais » que les diffusions ne relancent plus.

**Des applications installées depuis le Play Store** (27 décembre, à la main avec le propriétaire). Gemini et Google
Tasks se sont installées depuis le magasin ; Tasks s'affiche, Gmail montre les messages du compte, Gemini charge son
contenu, sauf un lancement dont toutes les requêtes ont expiré (défaut corrigé le 28 décembre, ci-dessous). Aucun e2e ne
refait ces parcours, qui demandent un compte. Ce que ces essais ont fait ajouter ou corriger, avec ses preuves :
- *installation* : applications en plusieurs APK (`process-install-splits`) ; signatures v1 vérifiées, refus d'un autre
  signataire, d'un retour en arrière ou d'un APK modifié (`process-install-signatures`) ; dates d'installation. Non
  faits : modules isolés, mise à jour des paquets de l'image (désinstaller : fait le 2 janvier, ci-dessous) ;
- *paquets et activités* : l'état des composants survit au redémarrage (sans e2e : 379 états écrits au premier
  lancement du magasin) ; `startActivities` (`process-start-activities`) ;
- *services* : `usagestats` (aucune statistique tenue), `wifi` (présent, éteint), périphériques audio (le haut-parleur,
  et le microphone s'il y en a un) (`host-services`, `host-platform`) ; les modules partagés de GmsCore, dont Cronet, dans
  toute application (`process-gms-modules`) ;
- *JNI* : méthodes `@CriticalNative` ; Java lit la mémoire d'une bibliothèque native à son adresse réelle, là où elle
  est projetée (`jni_critical_natives`, `libcore_memory_at_real_addresses`, `process-native-lib` et sa version arm64) ;
- *dessin* : `Picture`, `PathIterator`, contours de texte, régions, bitmaps partagées entre processus et de
  configuration HARDWARE, axes des polices variables (`host-picture`, `host-drawing`) ; `RenderEffect` est créé mais
  sans effet, car les fenêtres sont dessinées en logiciel ;
- *`libandroid`* : 285 fonctions sur 459 (215 le matin) : performance, santé du système, température, choix du réseau
  et requêtes DNS (`bionic_android_functions`, `arm64_android_functions`, `ndk_network.c`, `host-net`) ;
- *`/proc` et `/sys`* : voir ci-dessous.

**`/proc` et `/sys`** (2 janvier, `runtime/vfs/procfs.cpp`, `cpu_info.cpp`, `memory_map.cpp`, `host_threads.cpp`), aux formats de Linux 6.12 :
- la machine : `cpuinfo` (la forme x86, ou celle d'arm64 quand les bibliothèques de l'application sont arm64), `meminfo` (mêmes chiffres
  que `Debug.getMemInfo`), `/sys/devices/system/cpu` (`possible`, `present`, `online`, `kernel_max`, `cpufreq`, `topology`, et
  `cpu_capacity` sur arm64 seulement, comme le noyau) ;
- le processus : `auxv`, `cmdline`, `comm`, `environ`, `limits`, `maps`, `mountinfo`, `mounts`, `oom_score_adj`, `smaps_rollup`, `stat`,
  `statm`, `status`, `cwd`, `exe`, `root`, `fd/`, `fdinfo/`, `task/` ;
- `/proc/<tid>` d'un fil, non listé mais présent, comme sur Linux. Les numéros sont ceux de `gettid()` ; `comm` est le nom donné par
  `pthread_setname_np`, `prctl` ou `Thread.setName` ;
- un lien de `/proc/self/fd` se rouvre même si le fichier est effacé ou n'a pas de chemin (`memfd`).

**Les refus** suivent la politique SELinux compilée de l'image (`untrusted_app`), pas une liste de mémoire : `stat`, `uptime`, `loadavg`,
`version`, `mounts`, `net`, `vmstat`, etc. donnent `EACCES`, `stat(2)` compris ; `/sys` se traverse sans se lister ; un autre processus
donne `ENOENT`. L'uid 1000 lit `version`.

**Aucun chemin de Windows** ne sort de ces fichiers : les images et fichiers de l'hôte sont `[anon:host]` dans `maps`.

Limites :
- Le fil principal garde un `gettid()` différent de `getpid()` (numéros de Windows). `/proc/self/task/<pid>` désigne quand même ce fil.
- `status` n'a ni masques de signaux ni changements de contexte ; `stat` met à zéro les signaux, les registres et les adresses du
  programme. `Seccomp` et `NoNewPrivs` valent 0, comme `prctl` le dit ici ; un vrai téléphone a un filtre.
- `meminfo` n'a que les lignes que Windows permet de remplir ; sa liste d'attente compte comme libre, `Cached` vaut 0.
- `smaps_rollup` : toute page privée compte comme modifiée ; `Pss` est exact jusqu'à 7 partages.
- `maps` n'a pas de ligne `libc.so` ni `libart.so` : ce code est celui de l'hôte.
- `environ` et `auxv` se lisent comme pour une application débogable.
- Absents : `smaps`, `cgroup`, `io`, `wchan`, `/proc/sys` (dont `boot_id`).
- arm64 : `cpuinfo` décrit le processeur du traducteur (concepteur 0x00, réservé aux logiciels), pas un vrai modèle.
- Les noms de la politique pour `platform_app`, `priv_app` et GMS, un peu plus larges, ne sont pas distingués de ceux d'une
  application ordinaire.
- `cpufreq` : minimum tiré du mode de gestion de l'alimentation de Windows ; maximum de CPUID (Intel) ou de Windows, sans le
  « boost » d'AMD.

Preuves : 9 tests unitaires (`thread_names`, `thread_numbers`, `proc_*`, `sys_processors`) ; e2e `process-proc` (Java),
`process-native-proc` et `process-native-proc-arm64`, trois passages chacun. Cinq e2e chronométrés trois fois avec et sans : mêmes
durées. **Non vérifié** : aucune comparaison avec un vrai téléphone, ni un processeur Intel, ni plus de 64 processeurs.

**Images animées et WebP** (28 décembre). GIF et WebP passent par les décodeurs d'Android 17 (`SkCodec` de Skia,
libwebp, Wuffs) et non plus par WIC. `ImageDecoder.decodeDrawable` rend un `AnimatedImageDrawable` qui s'anime,
`android.graphics.Movie` existe, et `Bitmap.compress` écrit du WebP, avec ou sans perte. Une animation cachée ou
arrêtée ne demande plus de dessin. Preuves : e2e `process-animated-image` (vraie fenêtre : les couleurs changent à
l'écran, puis `onAnimationEnd`) et `host-images` ; tests unitaires `image_animation_*` et `animated_image_*`, fichiers
tronqués et hostiles compris. Non fait : dans un `RenderNode` enregistré par l'application, l'image reste fixe. Non
vérifié : un WebP animé dans une fenêtre, `Movie` lu depuis une ressource, Windows Server ; alpha, filtre de couleur et
miroir n'ont que des tests unitaires.

**Un message Cloud Messaging reçu par une application** (28 décembre). C'est le critère de sortie de G5 dans l'ADR-002.
`fcm-demo` s'inscrit auprès du vrai GmsCore comme le fait `firebase-messaging` : une installation Firebase, puis le jeton
demandé au service `c2dm`. Avec le projet Firebase du propriétaire, l'installation est créée, le jeton accordé (après deux
`AUTHENTICATION_FAILED`, que l'application réessaie comme la bibliothèque de Google), et le message envoyé par la console
Firebase arrive dans l'application en deux secondes environ, par la connexion de GmsCore au port 5228 de Google. **Vérifié à
la main, une fois** : le fichier du projet n'est pas dans le dépôt, et l'envoi demande le compte du propriétaire. Ce que garde
un test : avec un projet inventé (e2e `net-fcm-refused`), Firebase refuse la clé, puis le serveur d'inscription répond
`FIS_AUTH_ERROR`. Non vérifiés : un message reçu quand l'application est fermée, la tenue de la connexion sur des heures.

**Google Maps et YouTube** (28 décembre, à la main, sans compte, applications de l'image Google).
- *Maps* : la carte se dessine et se déplace, la recherche « Eiffel Tower » propose des lieux, la fiche du lieu montre ses
  photos. Non essayés : itinéraires, navigation, position (l'appareil n'a pas de récepteur).
- *YouTube* : refus des cookies, accueil, recherche, vidéo lue dans les résultats puis sur sa page, avec titre, commentaires
  et suggestions, à vitesse normale. Non vérifiés : le son (jamais écouté), le plein écran, un compte, une longue lecture.
- Ce qui les arrêtait, avec ses preuves : un fournisseur désactivé installé quand même (`process-bind`) ; l'APK de
  l'application illisible des autres processus (`vfs_launched_application_file`) ; un nom de classe avec des barres obliques et
  `Unsafe` au bout d'un tableau (`host-libcore`) ; `MediaRouter`, sessions multimédias et `AudioRecord` absents ; plus de
  16 arguments à une méthode native ; pile seulement réservée ; natives de `Surface` et contrepartie d'`androidx.webkit`
  absentes. Quinze appels de service restent sans réponse pendant l'essai de YouTube (28 au premier).

**Le réseau du PC** (28 décembre). `connectivity` annonçait toujours le même réseau Ethernet inventé. Il donne maintenant celui
de Windows : adresses, routes, DNS, domaine, MTU, connexion limitée. `host_network.cpp` écoute quatre notifications de
Windows ; à chaque changement, l'application reçoit les rappels de `ConnectivityManager`, la diffusion
`CONNECTIVITY_ACTION` et ses `PendingIntent`, et ses demandes attendent, expirent ou échouent comme dans AOSP. Un réseau
revenu a un nouveau numéro. Quand Windows doute d'Internet, la sonde de `NetworkMonitor` tranche (page de connexion ou
rien). Une tâche qui exige un réseau s'arrête quand il part.
- Preuves : e2e `process-connectivity`, `process-job-network` et `host-platform`, trois passages, sur un réseau simulé
  (`AA_HOST_NETWORK`), pour ne pas dépendre du PC ; 2 tests unitaires sur la lecture de Windows. À la main, sans
  simulation, une application voit les vraies adresses, routes et serveurs DNS.
- **Non vérifié : une vraie coupure**, qui priverait le propriétaire de son réseau pendant l'essai.
- Limites : le Wi-Fi du PC est présenté comme un réseau Ethernet ; un seul réseau à la fois ; ni VPN ni proxy annoncés.

**Paquets d'une même identité : `android:sharedUserId`** (28 décembre). Des paquets signés par le même auteur peuvent avoir le
même uid : permissions communes, dossiers de données ouverts les uns aux autres, un seul processus s'ils lui donnent le même
nom. Seules les identités du système étaient reconnues. L'installation suit maintenant les règles d'Android : signature
différente refusée, changement d'identité par une mise à jour refusé, `sharedUserMaxSdkVersion` respecté. Un processus déjà
lancé reçoit les dossiers d'un paquet installé après lui.
- Preuve : e2e `process-shared-user`, trois passages (six installations dont un imposteur, lectures et écritures croisées).
- Corrigé en route : deux paquets qui écrivaient dans la même base SQLite ne voyaient pas leurs verrous, et une ligne était
  perdue. Les verrous portent maintenant l'identité du fichier, comme sur Android ; cela vaut aussi pour `/sdcard`.
- Écrire là où l'on n'a pas le droit répond `ENOENT` ou `EACCES`, comme sur un téléphone, et non plus `EROFS`.
- GMS et le Services Framework déclarent quitter leur identité commune après Android 15 (35) et 16 (36) : sur un appareil
  Android 17 neuf ils sont séparés, comme ici. Les refus relevés dans leur journal étaient donc normaux.
- Non fait : la migration d'une identité qui n'a plus qu'un paquet.

**Volumes et mode de sonnerie** (28 décembre). `StreamVolumes` et `AudioModes` reprennent `AudioService` : volume et muet de chaque
flux, touches, sessions, routes, mode d'appel, sonnerie, diffusions, valeurs gardées au redémarrage ; le mélangeur les
applique avec les courbes d'`AudioPolicyManager`, dans tous les processus de l'appareil, quel que soit leur paquet.
`Spatializer` répond qu'il n'y en a pas ; `LoudnessCodecController` donne les paramètres du haut-parleur d'un téléphone.
- Preuves : e2e `process-volume`, `process-volume-restart` et `process-loudness`, trois passages : le niveau lu dans le son
  mélangé change avec l'indice. **Jamais écouté à l'oreille**, ni comparé à un téléphone.
- Non faits : panneau du volume, « Ne pas déranger », vibreur (il vaut silence), volumes d'autres sorties, appui long.

**Barres du système** (28 décembre). Une application qui masque ou montre la barre d'état ou de navigation
(`WindowInsetsController`) est suivie : la fenêtre qui a le focus les contrôle, les autres apprennent le changement.
**L'appareil n'a toujours aucune barre par défaut** : le fichier `/data/system/system_bars` les ajoute, et leur place reste
vide, faute de SystemUI. Preuves : e2e `process-system-bars`, `-hidden` et `-none`, trois passages, pixels sondés. Non faits :
les barres qu'un balayage montre un instant.

**Services ajoutés le 28 décembre.** « surcharges : 1046 méthodes dans 79 classes, toutes reconnues » (`host-services`).
- *Sessions multimédias* (`process-media-session`) : `MediaSessionService` et `MediaSessionRecord` d'Android 17 : état,
  métadonnées, file, volume, contrôleurs prévenus, ordre selon ce qui joue, touches envoyées à la bonne session. Non faits :
  recherche vocale par appui long, accès par un écouteur de notifications, priorité des appels, media2.
- *Son* (`process-media-router`) : la route unique de l'appareil pour `MediaRouter` et `MediaRouter2`, les lecteurs actifs
  (`AudioPlaybackConfiguration`), `AudioRecord` : voir « Le microphone ».
- *Octrois d'URI et fournisseurs* (`process-providers`, `-refused`) : `checkUriPermission` accordait tout ; les octrois
  existent, une application ne lit plus le fournisseur non exporté d'une autre, et un fournisseur mort redémarre. Écarts : un
  client à référence stable est prévenu, là où Android le tue ; octrois persistants : voir « Les permissions d'URI gardées ».
- *Paquets* (`process-package-facts`, `-system`) : `checkSignatures` répondait toujours « même signature » ; il compare.
  Bibliothèques partagées de l'image, restrictions de l'utilisateur. Pas de filtre de visibilité des paquets.
- *Notifications déléguées* (`process-notification-delegate`) ; *accessibilité, rôles, protection avancée*
  (`process-watchers`, `-system`) : personne ne tient de rôle, donc les écouteurs de rôles ne sont jamais appelés.
- *Position, batterie, trafic, stockage* (`process-device-answers`, `-system`) : ce que rend un appareil qui n'a pas la chose.
  Le trafic et la batterie ne sont pas enregistrés dans le temps.
- *Récupération des clés* (`process-recovery`, `-refused`) : le fichier de certificats est vérifié pour de bon ; aucune clé
  récupérable, faute de verrou d'écran.
- *Heure et fuseau* (`process-time`, `-system`) : `time_detector` et `time_zone_detector`, sans lesquels l'assistant de
  configuration de Google s'arrêtait. L'heure est celle de Windows ; la changer depuis l'appareil est refusé.
- *Mort d'un processus* (`host-processes`) : un processus qui en appelle un autre apprend sa mort ; il attendait pour toujours.
  C'est ce qui bloquait par moments « Ajouter un compte » (`process-playstore-add-account`, `process-gmscore-add-account`).
- *XML lu jusqu'au bout* (`host-platform`) : l'analyseur répond encore ; `com.android.phone` ne plante plus avec la Messagerie.

**Bibliothèques natives, suite** (28 décembre).
- *Images partagées* : `AHardwareBuffer`, `HardwareBuffer`, `EGLImage` et `AImageReader`, `ASurfaceTexture`
  (`native_buffers_*`, x86_64 et arm64, `process-gl-native`). Windows n'a pas de mémoire commune au processeur et à tout
  pilote : la texture est une copie, tenue à jour. Non faits : plusieurs couches, mipmaps, profondeur, envoi à un autre processus.
- *`libjnigraphics`* : 39 symboles sur 39, `AImageDecoder` compris (`process-native-images`, `-arm64`). Limites : précision
  de 8 bits par composante pour F16, 1010102 et les PNG de 16 bits, un BMP coupé est refusé.
- *`libandroid`* : 400 symboles sur 459 : polices (les mêmes que celles de Java), OBB, `AActivityManager`, `AStorageManager`…
  (`process-native-system`, `-arm64`). `ANativeService` et `ANpuBuffer` n'ont que des tests natifs. `libmediandk` : 273 sur 379.
- *Méthodes natives de plus de 16 arguments sur la pile* : le plus long qu'une méthode DEX permette passe, dans les deux architectures (`process-native-lib`).
- *Pile entière* (`elf::commit_stack`) : Windows ne fait que réserver la pile d'un fil et la donne page par page ; une fonction
  qui descend de plus d'une page d'un coup, ce que le code compilé pour Android fait sans prévenir, finissait le processus
  sans un mot. Elle est donnée d'avance.
- *Un processus qui meurt dit pourquoi* (e2e `native-host-fault`, `native-call-nowhere`) : « Fatal signal 11 (SIGSEGV) », la
  bibliothèque, la fonction et le décalage. Une faute dans une fonction de l'hôte n'arrive toujours pas au gestionnaire
  `SIGSEGV` de l'application.
- *`Surface`* (`process-surface-control`) : cadence, mise à l'échelle, surface d'une couche, libération. Non faits : une
  `Surface` dans un `Parcel`, `attachAndQueueBufferWithColorSpace`.

**Les couches d'une application** (2 janvier, `ASurfaceControl`, `ASurfaceTransaction`, `SurfaceControl.Transaction.setBuffer`). Un moteur
(Chromium, Flutter, un lecteur vidéo) compose lui-même sa fenêtre avec des couches à lui ; `libandroid` n'avait aucune de ces fonctions, et
une bibliothèque qui en demande une ne se chargeait pas.
- Chaque couche a son tampon (`AHardwareBuffer`, rempli par le processeur ou par OpenGL), sa position, son échelle, sa partie visible, la
  partie de son tampon qu'elle montre, son quart de tour ou son miroir, son opacité, sa couleur, son ordre et son parent. Le compositeur
  ignorait jusque-là la partie visible (`setCrop`), la matrice et le cadre de destination, pour toutes les fenêtres.
- Une transaction dit quand elle est appliquée, quand elle est affichée, et rend chaque tampon quand un autre l'a remplacé à l'écran,
  avec les statistiques qui le nomment. `setBuffer`, `unsetBuffer` et `setGeometry` de Java font de même.
- L'application est un processus à part : sa couche et son image arrivent ensemble au processus qui compose.

Acceptés **sans effet** : région abîmée, métadonnées HDR et tables de couleurs, cadence, échéance, heure d'affichage demandée ; aucune
barrière (descripteur −1 : l'image est prête quand la transaction est appliquée). Les espaces de couleurs autres que sRGB sont
convertis, sans HDR. Il manque à `libandroid` 16 symboles sur 459 : les entrées d'une fenêtre imbriquée (`AInputReceiver`,
`AInputTransferToken`), `AMemoryBudgetManager` et un symbole que le NDK n'offre pas.

Preuves : e2e `process-native-surface`, `-arm64` et `-single-process` (13 couches, 28 pixels sondés, l'ordre des rappels), trois
passages chacun ; `surface_compositor_walks_the_layer_tree` (dont une couleur en Display P3, calculée à part). **Non vérifié** : un vrai moteur qui s'en sert, et un vrai appareil.

**Les PDF** (2 janvier, `PdfRenderer`, `PdfEditor`). Ouvrir un PDF échouait faute de méthodes natives. Le moteur PDF d'Android est dans
l'image système : il s'exécute maintenant tel quel, à la place d'un moteur réécrit ; rien de lui n'est dans le dépôt.
- Lire : pages dessinées à toute échelle, texte, recherche, liens, formulaires remplis, document réécrit.
- Modifier : dimensions et cadres, page transformée et coupée, page retirée.
- Le chargeur ELF a pour cela des **espaces de noms**, comme celui de bionic : les bibliothèques d'un module de l'image et celles d'une
  application ne se confondent plus, même quand elles portent le même nom (`libpng.so`, `libjpeg.so`).
- Le code natif d'une application a aussi **`libicu.so`**, que le NDK offre depuis Android 12 : celle de l'image, avec ses données et la
  langue choisie en Java, depuis du code x86_64 ou ARM64.

Non fait : **créer un PDF** (`PdfDocument` : la partie PDF de Skia n'est pas dans le dépôt). Le nom d'un champ de
formulaire est nul : l'image laisse cette fonction éteinte.

Preuves : e2e `host-pdf` (un document écrit par le test, lu, rempli, modifié, relu), `process-native-system` et `-arm64` (ICU), trois passages
chacun ; `check_namespaces` dans les tests `elf_*` et `arm64_lib*`. **Non vérifié** : un vrai lecteur de PDF qui s'en sert.

**Imprimer** (2 janvier, `PrintManager`). Une application imprime par le dialogue d'Android, celui de l'image (`PrintSpooler`, dans son
processus, qui dessine l'aperçu dans un troisième). Les imprimantes de Windows y sont celles d'un service d'impression de l'hôte,
`com.anyandroid.print` (`apps/print`), présent si le PC en a une quand l'appareil démarre : papiers, marges, résolutions, couleur et
recto verso viennent du pilote. « Save as PDF » enregistre par le sélecteur de fichiers de l'image. Une page web s'imprime aussi
(`WebView.createPrintDocumentAdapter`, par WebView2), comme le font la plupart des applications de courriel.
- Le dialogue suit l'application (papier, sens, gris, recto verso), retient la dernière imprimante, et change copies, pages et options.
- Preuves, trois passages chacun : e2e `process-print` et `-again` (imprimante simulée : couleurs, marges et options de chaque page),
  `-cancelled`, `process-print-pdf` et `-read` (le fichier relu après un redémarrage), `process-webview-print` (une page web de deux
  feuilles) ; 4 tests unitaires `host_printers`.
- À la main : du dialogue au vrai pilote « Microsoft Print to PDF » (600 ppp, deux pages, marges justes) ; noms de quatre imprimantes lus.
- Limites : pas de liste d'imprimantes du réseau que Windows ne connaît pas (le `BuiltInPrintService` de l'image n'est pas lancé) ; ni
  options propres au pilote, ni recommandations de services. Ce qu'une application dessine en PDF (`PdfDocument`) ne s'imprime pas
  encore. Annuler après l'envoi n'arrête pas l'imprimante. La commande d'impression de Gmail n'a pas été essayée.

**Reconnaître la parole** (2 janvier, `apps/recognition`). `SpeechRecognizer` et l'écran de `ACTION_RECOGNIZE_SPEECH` se servent des
reconnaisseurs SAPI 5 de Windows, hors ligne. L'appareil a une application système de plus, `com.anyandroid.stt`, absente quand le PC
n'a aucun reconnaisseur : prêt, début, niveau, résultats partiels, résultats avec leur confiance ; langue, nombre de résultats et son
donné par l'application (`EXTRA_AUDIO_SOURCE`) ; erreurs de permission, d'occupation, de langue, de silence.
- Corrigé en chemin, pour toutes les applications : `Binder.getCallingPid()` vaut 0 dans un appel `oneway` reçu par une application ;
  un dialogue montré dans `onCreate` ne recevait aucun toucher, la fenêtre de l'activité passant devant ; `registerAttributionSource` ;
  démarrer une activité exportée d'un paquet que l'application ne voit pas.
- Preuves, trois passages chacun, sur des reconnaisseurs simulés : e2e `process-recognition`, `-none`, `-hidden`, `-silence`,
  `-screen` ; 6 tests unitaires `host_recognizers`.
- À la main (`tools/dev/try-recognition.sh`), le reconnaisseur français de ce PC sur cinq phrases dites par une voix de synthèse : quatre
  exactes, la cinquième en troisième proposition.
- Limites : **jamais essayé avec un vrai micro** ; une dictée s'arrête à la première phrase ; ni sessions segmentées, ni mots favorisés,
  ni détection de la langue, ni durées de silence choisies par l'application ; pas de réponse à `ACTION_GET_LANGUAGE_DETAILS` ;
  `createOnDeviceSpeechRecognizer` indisponible ; « fr-CA » n'est pas servi par un reconnaisseur « fr-FR ».

**Partager** (2 janvier, `Intent.createChooser`). « Partager » ouvre la feuille d'Android, celle de l'image (`IntentResolver`, dans son
processus) : le texte ou l'aperçu de l'image, puis les applications qui l'acceptent. Une seule : elle s'ouvre aussitôt. Une application
installée pendant que la feuille est ouverte y entre. L'application choisie part au nom de celle qui partage
(`startActivityAsCaller`), lit l'image donnée et aucune autre, et l'application qui partage apprend laquelle c'est.
- Corrigé en chemin, pour toutes les applications : `Activity.getReferrer()` répondait toujours null au lancement ; il dit qui lance,
  si l'activité voit ce paquet (`<queries>`, résultat attendu, droit sur un Uri). Une recherche d'activités suit l'ordre de
  `ComponentResolver` : seule une application privilégiée a une priorité.
- Preuves, trois passages chacun : e2e `process-share` et `process-share-only`.
- Limites : aucun contact suggéré dans la feuille ; **« Print » dans la feuille ouvre l'écran d'impression puis s'arrête**, car
  l'image d'Android fabrique là un PDF (`PdfDocument`, absent) ; rien n'est partagé avec les applications de Windows.

**« Ouvrir avec »** (2 janvier). Quand plusieurs applications conviennent à un intent, Android demande, par l'écran du framework
(`ResolverActivity`, dans le processus « system:ui ») ; avant, la première trouvée était lancée. « Toujours » est retenu d'un démarrage à
l'autre, tant qu'aucune nouvelle application ne convient ; « Une seule fois » propose d'abord la dernière choisie.
- Preuves, trois passages chacun : e2e `process-open-with`, `-again` (après un redémarrage, avec une troisième application, puis sans
  elle) et `-gallery` (la Galerie de l'image montre la photo d'une autre application).
- Limite : l'approbation des domaines n'est pas faite. Un lien web que déclarent plusieurs applications fait demander, là où Android
  ouvrirait le navigateur ou l'application approuvée.

**Désinstaller une application** (2 janvier, `PackageDeleter`, `PackageChanges`). Rien ne se désinstallait. L'application qui en a
installé une autre la retire sans demander ; les autres passent par la question d'Android, celle du `PackageInstaller` de l'image.
L'application est arrêtée, puis partent ses données, son code et ce que chaque service garde d'elle : permissions, clés, alarmes, tâches,
notifications et canaux, raccourcis, comptes, accès donnés, choix d'ouverture. Les trois diffusions d'Android suivent. Réinstallée, elle
ne retrouve rien et reçoit un autre uid ; désinstallée en gardant ses données (`DELETE_KEEP_DATA`), elle les retrouve.
- Preuves, trois passages chacun : e2e `process-uninstall` (en marche, affichée, son service lié ; bloquée ; données gardées), `-asked`
  (le dialogue de l'image, annulé puis accepté), `-back` (réinstallée par un système qui ne tournait pas) ; test unitaire
  `vfs_remove_package_data`.
- Corrigé en chemin, pour toutes les applications installées : la version d'Android qu'elles visent était inconnue (`-1`), et elles
  étaient traitées comme des applications d'avant Android 8 (canal de notification par défaut, comptes et numéro de téléphone trop
  visibles) ; leurs tâches planifiées (`JobScheduler`) se mélangeaient d'une application à l'autre (e2e `process-job-uids`).
- Limites : ni les applications de l'image, ni celle qu'AnyAndroid a lancée, ni l'archivage. **Non vérifié** : désinstaller depuis le
  Play Store lui-même, avec le compte du propriétaire.

**Une mise à jour remplace l'application comme sur Android** (2 janvier, `PackageService`, `PackageDeleter`, `PackageInstallerService`).
L'ancienne version tourne jusqu'à ce que la nouvelle soit vérifiée : une mise à jour refusée ne l'arrête pas. Chaque version a son
dossier (`/data/app/<nom>-<n>`) ; les restes d'une coupure sont effacés au démarrage suivant.
- Les applications l'apprennent dans l'ordre d'Android : `PACKAGE_REMOVED` (remplacée), `PACKAGE_ADDED`, `PACKAGE_REPLACED`,
  `MY_PACKAGE_REPLACED`, puis la réponse à l'installateur. Ses notifications affichées sont retirées ; ses fichiers, autorisations,
  canaux, alarmes et tâches restent. Un module ajouté avec `setDontKillApp` se charge dans l'application en marche.
- Preuves, trois passages chacun : e2e `process-update`, `process-update-later` (après un redémarrage), et 34 suites voisines.
- Limites : les canaux de notification ne survivent pas à un redémarrage d'AnyAndroid (Android les garde dans
  `notification_policy.xml`), défaut plus ancien trouvé ici. **Non vérifié** : une mise à jour faite par le Play Store lui-même.

**Le code de l'appareil est Windows Hello** (2 janvier, `host_hello.h`, `DeviceCredential`, `AuthService`), quand la personne l'a
configuré. Une application de mots de passe ou de notes peut demander « est-ce bien vous ? » :
- `BiometricPrompt` ouvre l'invite de Windows devant la fenêtre de l'appareil, avec le nom de l'application, son titre, son sous-titre
  et sa description. Une seule demande à la fois ; une demande annulée, remplacée, d'une application morte ou passée derrière ne
  réussit plus, même si Windows répond ensuite.
- Windows ne dit pas si un visage, un doigt ou le code PIN a servi : c'est toujours le code de l'appareil, jamais une biométrie. Une
  application qui n'accepte que `BIOMETRIC_STRONG` ou `BIOMETRIC_WEAK` apprend qu'il n'y a pas de capteur.
- `KeyguardManager` : `isDeviceSecure`, `isKeyguardSecure`, `createConfirmDeviceCredentialIntent` (application de l'hôte
  `com.anyandroid.credential`). L'activité de Settings ne répond plus : elle rend `RESULT_OK` quand elle ne trouve pas de code d'Android.
- Keystore : une clé `setUserAuthenticationRequired` sert pendant sa durée après une vérification, ou pour la seule opération passée à
  `BiometricPrompt`. Elle reste logicielle, sans attestation. Un code tapé dans une application, même Settings, n'ouvre rien.
- Preuves, trois passages chacun, sur des réponses simulées : e2e `process-hello`, `-none`, `-interrupted`, `-confirm`, `-keys`, `-typed`,
  `-typed-refused` ; 4 tests unitaires `host_hello`.
- Mesuré le 2 janvier : se déclarer « sûr » ne change rien à la connexion d'un compte Google. La page de `process-gmscore-add-account`
  s'affiche douze fois sur douze, six avec Hello simulé et six sans, à l'identique au pixel près, sans plantage.
- **Jamais essayé : la vraie invite de Windows** (`tools/dev/try-hello.sh`, à lancer par le propriétaire). Windows Hello n'est pas
  configuré sur ce PC.
- Limites : l'appareil est « sûr », jamais « verrouillé ». Windows ne signale pas un code PIN supprimé puis recréé : les clés restent
  valables, alors qu'un téléphone les invaliderait. Les clés sont dans un fichier sans chiffrement : la vérification arrête une
  application, pas un autre programme du PC. `onAuthenticationFailed` et `onDialogDismissed` ne sont jamais envoyés ; ni le logo ni la vue
  de contenu de l'application ne sont montrés. Avec `--single-process`, rien ne sépare l'application du système.

**Le sélecteur de fichiers a tous ses emplacements** (2 janvier). « Ouvrir » et « Enregistrer sous » n'offraient que « Recent » :
`queryIntentContentProviders` cherchait dans la seule application en cours. Images, Videos, Audio, Documents, Downloads et le stockage de
l'appareil y sont (e2e `process-documentsui`). Un service ou un paquet désactivé dans son manifeste n'est plus trouvé ni lancé.

**Bibliothèques natives des applications de l'image** (2 janvier). Celles que PrintSpooler, Camera2, Gallery2 ou LatinIME ont dans
`/system/lib64` se chargent, et `libnativehelper.so` du NDK est là (e2e `process-native-system` et `-arm64`). **Non vérifié** : les
autres applications que PrintSpooler. Une bibliothèque native attend maintenant sur un tube que Java a créé (test unitaire
`bionic_waits_on_a_pipe_of_java`) : elle recevait `EAGAIN`.

**Lire un texte à voix haute** (2 janvier, `TextToSpeech`). Le moteur `com.anyandroid.tts` (`apps/speech`) est une vraie application
système : il étend le `TextToSpeechService` d'Android 17 dans son propre processus, et donne au service les sons et les mots que rendent
les voix de Windows (`Windows.Media.SpeechSynthesis`). L'appareil ne l'a que si le PC a une voix quand il démarre.
- Preuves : e2e `process-speech` (langues, voix, lecture, mot en cours, deux files, arrêt pendant et avant le son, `synthesizeToFile`
  relu), `process-speech-none` (sans voix : `ERROR`), `process-speech-hidden` (application visant Android 14 sans `<queries>` :
  `ERROR`), trois passages chacun ; 5 tests unitaires `host_voices`.
- À la main (`tools/dev/try-voices.sh`, des fichiers WAV, rien n'est joué) : trois voix, toutes françaises, 3,0 à 3,5 s pour une
  phrase, 8 mots repérés, débit et abandon vérifiés. **Non vérifié** : ces fichiers à l'oreille, et une vraie application qui lit.
- Limites : Windows rend tout le texte avant le premier son ; une voix ajoutée à un PC qui n'en avait aucune demande un
  redémarrage ; ni écran de réglages, ni exemple de texte (`GET_SAMPLE_TEXT`). Seule la forme `<intent>` de `<queries>` est essayée.
- Comme sur Android, `onRangeStart` d'un `synthesizeToFile` a ses arguments permutés (`FileSynthesisCallback` d'AOSP).

**`WebView`, suite** (28 décembre) : stockage des pages, téléchargements, `insertVisualStateCallback`, et la contrepartie de la
bibliothèque `androidx.webkit` pour `WEB_MESSAGE_LISTENER` et `DOCUMENT_START_SCRIPT` (e2e `process-webview-storage`,
`-support`). Limites : messages en texte seul, sans ports ; les autres fonctions d'`androidx.webkit` ne sont pas annoncées.

**`JNI_OnLoad` sans le verrou du runtime** (28 décembre). `Runtime.nativeLoad` appelait `JNI_OnLoad` en gardant le verrou
global, que toute autre fonction native rend : un `JNI_OnLoad` qui attendait un fil lancé par lui restait bloqué si ce fil
touchait à un fichier, à un socket ou à JNI. `e2e-process-native-lib-arm64` échouait ainsi parfois. `JNI_OnLoad` est
maintenant appelé comme une méthode native, et un second fil qui charge la même bibliothèque attend sa fin (algorithme
d'ART). Preuves : les e2e `process-native-lib` et `process-native-lib-arm64` lancent un tel fil (l'ancien programme échoue
aux deux ABI), test unitaire `jni_on_load_runs_without_the_vm_lock`, 30 lancements ARM sur 30 sous charge. Non fait : les
constructeurs d'une bibliothèque (`DT_INIT_ARRAY`) tournent encore sous le verrou.

**Questions perdues aux services liés** (28 décembre). `ActiveServices` relâchait son verrou entre décider et envoyer :
quand une application liait un service qu'une autre arrêtait au même moment, le message partait avant la création du
service, ou vers un service déjà arrêté. ActivityThread l'ignore, et l'application attendait sans fin. À la relecture
(jamais observé) : une liaison pouvait aussi être rendue sans objet Binder quand le service répondait pendant
`bindService`. Chaque opération se fait maintenant
sous un seul verrou, envois compris, comme dans AOSP ; les clients sont prévenus ensuite, chacun dans l'ordre. Dans
`AccountService`, une réponse plus rapide que `bindService` ne laisse plus la connexion ouverte. Preuve : e2e
`process-accounts-questions`, 300 `getAccountsByTypeAndFeatures` de trois fils à la fois. Avant : trois échecs sur trois,
bloqué après 3 à 24 réponses ; après : 300 réponses, trois passages sur trois. C'est l'appel sur lequel Gemini restait
bloqué ; pas encore revu avec Gemini lui-même, qui demande le compte du propriétaire.

**Premier plan du Play Store et lignes de journal** (26 décembre). Le Play Store plantait en arrière-plan à côté de
GmsCore : son service au premier plan de type `systemExempted` était refusé. La liste d'exemption d'énergie du système
le permet maintenant, comme sur un téléphone (e2e `host-services` et `process-gmscore-settings`, qui échoue désormais si
une application plante). Les lignes de journal de deux processus se mélangeaient sous charge : chacune est une seule
écriture système (tests `bionic_log_lines_are_single_writes` et `standard-output`).

**Langue et fuseau horaire** (25 décembre). Les applications étaient toujours en anglais et à l'heure GMT. Avec
`--window`, l'appareil prend la langue d'affichage et le fuseau de Windows ; `--locale` et `--timezone` les
choisissent ; sans eux ni fenêtre, en-US et GMT, pour que les tests ne dépendent pas de la machine. Ils passent par
`persist.sys.locale` et `persist.sys.timezone`, les mêmes dans tous les processus et pour le code natif. Preuves : e2e
`process-region` et `process-region-default`, test `windows_time_zones` ; essayé à la main sur un
Windows français : l'Horloge d'AOSP en français, à l'heure de Paris, sur 24 heures. Non faits : changer de langue ou
de fuseau en cours d'exécution (`TIMEZONE_CHANGED`, `LOCALE_CHANGED`).

**Deux corrections du même jour.** `PackageManager.getPackageInfo` ne rendait aucun composant (e2e `host-platform`).
Les sockets d'un fil qui porte une étiquette de trafic plantaient GmsCore et le Play Store faute de
`TrafficStats.native_tagSocketFd` (e2e `host-net`, `process-gmscore-settings`) ; les octets ne sont pas
comptés par étiquette.

**`libmediandk` pour le code natif** (24 décembre). `mediandk_native.cpp` donne aux `.so` x86_64 et
arm64 `AMediaFormat` (valeurs typées d'`AMessage`, texte de `toString`, 163 clés avec leurs vraies
valeurs), `AMediaExtractor` (plage d'un descripteur, chemin, `AMediaDataSource` de l'application) et
`AMediaCodec` sur les mêmes décodeurs et extracteurs que Java : appels synchrones avec leurs délais,
rappels de `setAsyncNotifyCallback` sur un fil du codec (aucun après `stop` ou `flush` ; `stop` les
oublie), erreurs par état. Comportements repris des sources du NDK et, depuis le 25 décembre, de
`MediaCodec.cpp` à `android-17.0.0_r1`. La structure de rappels passée
par valeur a demandé une conversion de plus entre AAPCS64 et System V (`guest_by_value`). Preuves : 5
tests unitaires `mediandk_*` et les e2e `process-native-media` et `-arm64` (application sans code Java,
trois passages chacun) : le MP4 de ses assets donne 5 images, la première de CRC-32 26f85dc8, et 10 240
échantillons à 440 Hz par les rappels. WebRTC (`libjingle_peerconnection_so`) se charge : 38
bibliothèques de GmsCore sur 38. Non faits : `AMediaCrypto`, `AMediaDrm`, sources http (`AImageReader` et `AMediaMuxer` : faits le 28 décembre).

**Vidéo sur une `Surface` et `SurfaceTexture`** (25 décembre). `MediaCodec` et `AMediaCodec` configurés avec
une surface y montrent leurs images (`video_output.cpp`).
- **À l'heure et dans l'ordre.** Un fil par codec convertit chaque image en RVBA avec les couleurs du flux
  (BT.601, BT.709, BT.2020, plage pleine ou réduite, lues dans le SPS), la tourne (`KEY_ROTATION`), l'étire à la
  fenêtre ou la recadre (`setVideoScalingMode`) et la montre à l'heure demandée. `onFrameRendered`,
  `setOutputSurface`, `CONFIGURE_FLAG_DETACHED_SURFACE` et `KEY_ALLOW_FRAME_DROP` répondent. Le tampon revient au codec
  une fois l'image montrée.
- **`SurfaceTexture`** (`framework_surface_texture.cpp`, poignées 0x1142) reçoit les images d'un `Canvas`, d'une
  fenêtre EGL (heure d'`eglPresentationTimeANDROID` comprise) ou d'un codec, et les donne en texture externe :
  matrice, heure, espace de couleurs, attache et détache d'un contexte, erreurs d'Android 17. Côté pilote, une texture
  externe est une texture 2D ordinaire où l'image est copiée, et `samplerExternalOES` un `sampler2D`.
- **États du codec relus dans `MediaCodec.cpp` d'Android 17.** `stop` fait oublier `setCallback` ; après une erreur de
  décodage, `flush`, `getOutputFormat` et `releaseOutputBuffer` échouent jusqu'à `stop` ; `setCallback` est refusé en
  marche ; `AMediaCodec_setParameters` est accepté dès la création ; le format de sortie donne `rotation-degrees`.
- **arm64 : appels variadiques de toute longueur.** Un appel à `printf`, `scanf` ou `CallVoidMethod(...)` ne passait que
  huit mots de pile, et plaçait mal les entiers qui suivent un neuvième `double` : les derniers arguments étaient
  des valeurs au hasard. Ils sont maintenant retrouvés par le format ou la signature de la méthode.

Preuves, trois passages chacun : e2e `process-video` (vidéo tournée de 90° dans une `SurfaceView`),
`process-video-texture` (par une `SurfaceTexture` et l'OpenGL de l'application), `process-native-video` et `-arm64`
(`samples/native-video`, sans code Java), `process-surface-texture` et `host-media-codec`, avec les pixels exacts des quatre
couleurs du clip ; tests unitaires `video_output_*`, `mediandk_codec_states` et `arm64_calls_the_host`. Les deux
derniers échouent sans leur correctif. **Vitesse mesurée** avec `samples/native-video` modifié (hors dépôt) et une mire
H.264 de 1920x1080 de 4 s, étirée à une fenêtre de 1080x1920 : 120 images montrées sur 120 à 30 images par seconde,
239 sur 240 à 60, avec 1 ms de retard en moyenne et 14 au plus (trois passages). La première mesure en
montrait 3 sur 120 : Skia mettait 42 à 52 ms à étirer une image, et une image prête était jetée dès que la suivante
était due. L'étirement est maintenant écrit pour cela (`fit_picture`, test `video_output_scales_as_gl_linear`).
Jamais essayé avec un vrai lecteur. Non faits :
`TextureView` (décision, ADR-006), HDR, `ImageReader`.

**Vidéo dans `MediaPlayer` et `VideoView`** (25 décembre). `MediaPlayer` ne lisait que le son d'un MP4. Un
fichier qui a une piste vidéo est maintenant lu au fil de l'eau par `file_player.cpp`, d'après NuPlayer,
`NuPlayerDriver`, `NuPlayerRenderer` et `GenericSource` d'`android-17.0.0_r1`.
- **Lecture.** Le son mène l'horloge ; une image est remise à la `Surface` deux rafraîchissements d'avance, et sautée
  au-delà de 40 ms de retard. La première image se voit même en pause. `seekTo` dans ses quatre modes, boucle, fin,
  reprise après la fin, `stop` puis `prepare`, surface absente ou changée en cours de lecture, rotation du fichier.
- **Autour.** `setVideoScalingMode`, `getVideoWidth`, `getVideoHeight`, `getTrackInfo`, `getSelectedTrack`,
  `MEDIA_INFO_VIDEO_RENDERING_START`. La durée est celle de la piste la plus longue. Le fichier n'est plus chargé
  entier en mémoire, et le décodage ne tient pas le verrou global.
- **Compositeur : matrices des couches.** `setMatrix` et `setScale` étaient gardés sans effet : une `SurfaceView` de
  taille fixe (`setFixedSize`, qu'emploient `VideoView` et les jeux qui dessinent sous la définition de l'écran)
  s'affichait à la taille de son tampon, dans le coin de la vue. Position et matrice se multiplient maintenant le long
  des parents, et un tampon agrandi est filtré.
- **Sortie audio.** Le périphérique de Windows met un quart de seconde à s'ouvrir, et il s'ouvrait après la première
  période mélangée : environ 170 ms du premier son de chaque processus étaient perdues. Il s'ouvre maintenant avant.

Preuves, au moins trois passages chacune : e2e `process-video-view` (le vrai `android.widget.VideoView` lit un MP4 de
2 s jusqu'au bout, à la forme de la vidéo ; sondes aux quatre coins de la vue), `process-media-player-video` (chaque
façon de se déplacer reconnue à l'image montrée, pause, fin, boucle, sans surface, `reset`) et
`process-media-player-aac` ; test unitaire `surface_compositor_walks_the_layer_tree` (échelle, quart de tour, parent et
enfant, bord de l'écran). **Mesuré à la main** (hors dépôt), une mire de 1920x1080 de 4 s dans `VideoView`, trois passages
chacun : 120 images composées sur 120 à 30 images par seconde, 240 sur 240 à 60 ; avant le correctif du son, 114 et
227. Des copies du clip tournées de 90° et 270° ont aux quatre coins les couleurs que donne ffmpeg. Restent : la première
image attend l'ouverture du son (250 ms environ, une fois par processus). Non faits : sous-titres, choix d'une autre
piste, vitesse de lecture, flux réseau, DRM, autres formats que H.264 ; `MediaController` n'est pas essayé.

**Le reste de la libc que ces bibliothèques demandaient** (24 décembre). Les flux de zlib
(`deflate`, `inflate`, `deflateParams`, `inflateReset2`, dictionnaires) et ses fichiers (`gzopen` à
`gzvprintf`), `fscanf` et sa famille sur un flux avec les règles de bionic
(`%w8d`, `%b`, `%m[`, au plus un caractère rendu), `regcomp` et `regexec` avec la grammaire de NetBSD
qu'Android compile, `umask` partagé avec Java, `execvp` et sa famille (ENOENT, EACCES ou ENOSYS : aucun
programme n'est lancé). `strtol`, `atoi` et `wcstol` suivent `strtol.cpp` d'Android 17 et non plus la
fonction de Windows (`0b101`, bornes, `errno`). Preuves : tests unitaires `bionic_zlib_streams_and_gzip_files`,
`bionic_scanf_on_streams`, `bionic_regular_expressions`, `bionic_umask_and_exec`,
`bionic_integers_from_text` et `arm64_zlib_scanf_and_regex`, qui rejoue zlib, `scanf` et `regex.h` en ARM64
traduit ; hors dépôt, 20 000 flux aléatoires échangés dans les deux sens avec le vrai zlib et
41 000 expressions comparées à celles de bash et de GNU sed, sans écart. Les octets compressés diffèrent
de ceux de zlib (même contenu une fois lu), et `Z_BLOCK` et `Z_TREES` ne s'arrêtent pas aux limites
de bloc. Absents, dits dans l'en-tête de `zlib.cpp` : `inflateBack`, `inflateSync`, les copies de flux et
les en-têtes gzip choisis par l'application.

**Cadence et couches des fenêtres** (25 décembre).
- **OpenGL ne retient plus l'application** (GL4). `eglSwapBuffers` attendait le pilote, copiait l'image et la
  postait : 9,1 ms du fil de l'application par image de 1080x1920. Une surface a maintenant trois tampons de
  couleur et un fil à part lit les images : 0,05 à 0,2 ms.
- **Les images passent d'un processus à l'autre sans copie ni attente** (`shared_frames.h`). L'enfant écrivait
  dans deux tampons en alternance, sans savoir si le premier processus lisait encore : une image pouvait être
  copiée pendant qu'elle était réécrite. Il y en a trois, échangés par une opération atomique, et le premier
  processus compose l'image là où elle est. Sa prise passe de 3,9 ms à 3 µs (médianes), sur le fil qui porte
  aussi les appels système de l'application.
- **Une fenêtre fermée rend ses couches et sa mémoire.** Le premier processus les gardait toutes jusqu'à la mort de
  l'application, et `WindowService` ne détachait pas l'ancienne surface d'une activité qui revient : après 25
  allers et retours dans `two-screens`, il composait 26 fenêtres plein écran l'une sur l'autre à chaque
  image et avait grossi de 405 Mio. Une seule est composée maintenant, et il a grossi de 8 Mio. Règles
  d'Android 17 : `WindowState.setClientSurface` et `destroySurface` (lus dans le `services.jar` de l'image), et
  `RequestedLayerState::canBeDestroyed` de SurfaceFlinger (ni `SurfaceControl` ni parent). Une couche que plus
  personne ne tient est gardée 2 s : dans un `Parcel`, elle n'est ici qu'un numéro.

Preuves : e2e `process-nav-layers` (deux couches dans l'arbre après trois allers et retours) et tous les
`process-gl-*`, trois passages chacun ; tests unitaires `gl_images_are_delivered_in_order_while_drawing` et
`shared_frames_*` (4 000 images écrites sans attendre : aucune déchirée, la dernière toujours lue). Mesures
faites sur `aa.host.GlProbe`, une scène presque vide : une image toutes les 16,7 à 17,5 ms. L'écart à 60 images
par seconde vient du ramasse-miettes, qui arrête cette application 42 ms toutes les 1,8 s. **Aucun vrai jeu n'a
été mesuré.** Un point non expliqué : `process-gmscore-add-account-single-process` a échoué une fois pendant ces
passages, puis réussi quatre fois seule et dans la campagne complète (réseau et attentes fixes ; cause inconnue).

**Stockage partagé, MediaStore et Gallery2** (25 décembre). Gallery2 de l'image montre deux photos
posées dans `/sdcard/DCIM/Camera` : couverture de l'album, grille, photo en plein écran à sa pleine
définition et dans le sens de son EXIF, glissement vers la suivante, zoom d'un double appui. Il a fallu :
- **un seul `/sdcard` par appareil** (`<données>/sdcard`), et non plus un par application ; une
  application n'y voit pas `Android/data/<autre paquet>` ni `Android/obb/<autre paquet>`, MediaProvider et
  `ExternalStorageProvider` voient tout ; l'ancien dossier par application y est versé au premier
  lancement. `--push` se répète ;
- **la session de stockage de MediaProvider** (`StorageSessions`, comme `StorageUserConnection`) : son
  démon FUSE reçoit une vraie paire de sockets à messages, répond à `FUSE_INIT`, et l'analyse du volume
  remplit MediaStore. Aucun fichier ne passe par FUSE : le VFS sert `/sdcard` lui-même. `read`,
  `write`, `readv` et `writev` natifs sur une socket AF_UNIX passaient par le VFS et échouaient ;
- **les permissions dérivées** (`SplitPermissions`, 27 règles des fichiers de permissions de l'image) : une
  application visant une vieille API qui demande `READ_EXTERNAL_STORAGE` demande aussi
  `READ_MEDIA_IMAGES`, comme sur un téléphone ;
- **un `byte[]` vide dans SQLite** : il était écrit comme `NULL`. C'était la cause de l'échec « FOREIGN KEY
  constraint failed » de `androidx.work` dans MediaProvider ;
- **les décodeurs d'images** : `BitmapRegionDecoder` n'existait pas ; `BitmapFactory` ignorait `inBitmap`
  et `inPremultiplied`, et lire les dimensions puis les pixels du même descripteur donnait `null` ;
  `ImageDecoder` ignorait taille, découpe, options et orientation EXIF. Les trois partagent les tailles et
  l'échantillonnage de Skia (`SkAndroidCodec`, `SkSampledCodec`). Une image mise à la densité de
  l'écran est interpolée comme par HWUI, et non plus prise au pixel le plus proche : l'icône du pavé
  numérique de Messaging, recalculée à part, est la même à un niveau près sur ses 3 969 pixels (avant, 908
  s'écartaient, jusqu'à 175 niveaux). Une icône que le framework demande à une autre taille
  (`ResourcesImpl`, par `ImageDecoder`) a cette taille : le menu du Play Store était dessiné en 96 pixels au
  lieu de 84. Le bloc `npTc` d'un 9-patch est
  rendu à Java comme sur un téléphone : le fil OpenGL de Gallery2 s'arrêtait en le lisant.

Preuves, sur le vrai framework : e2e `process-gallery-album` et `process-gallery-photo` (trois passages
chacun ; des raies d'un pixel de la photo y sont noires et blanches en plein écran, grises dans la
vignette), `host-images` (74 lignes, WebP compris : tailles, `inBitmap`, densités, descripteur lu deux fois, régions
dans l'image, à cheval sur son bord et dehors, les huit orientations, `PostProcessor`), `host-sqlite` et
`host-services` complétés ; `process-native-lib` et `-arm64` pour les sockets ; tests unitaires
`vfs_shared_storage` et `graphics_image_decoder_png_and_ninepatch`. Le script d'entrée a un pas
`swipe X1 Y1 X2 Y2 [MS]`, comme `input swipe`. Non faits : pixels toujours en ARGB_8888 et sRGB
(`inPreferredConfig`, `inPreferredColorSpace` et les masques alpha ignorés) ; `BitmapRegionDecoder` garde
toute l'image décodée en mémoire ;
gain maps ignorées ; l'identifiant de quota par projet d'un fichier accepté sans être gardé.

**J9 fait : navigation, toasts et dialogues, fenêtres composées comme sur un téléphone.**
- Le service `notification` de l'hôte (`NotificationService`) reprend la file de
  NotificationManagerService : un toast à la fois, au plus 5 par paquet, 2 s (`LENGTH_SHORT`) ou
  3,5 s (`LENGTH_LONG`), 333 ms de plus pour un toast texte et 250 ms de plus après un toast
  texte. Un toast texte est montré comme le fait `ToastUI` de SystemUI, avec le `ToastPresenter`
  du framework et sa vue `transient_notification`, dans le processus de l'application (la mise en
  page de SystemUI, avec l'icône de l'application, n'est pas chargée) ; un toast personnalisé
  passe par le `Toast.TN` de l'application, comme sur un téléphone.
- Les notifications publiées sont montrées par Windows (23 décembre) : avec `--window` ou
  `--host-notifications`, le titre (`EXTRA_TITLE`, sinon le libellé de l'application) et le texte
  deviennent la bulle d'une icône de la zone de notification, que Windows 10 et 11 présentent en
  notification ; une notification annulée l'efface ; un clic envoie son `contentIntent` et
  l'annule avec `FLAG_AUTO_CANCEL`, comme SystemUI. Pas d'affichage pour une importance
  `IMPORTANCE_MIN` ni pour une mise à jour `FLAG_ONLY_ALERT_ONCE`. Prouvé par l'e2e
  `process-deskclock-windows-notification` (la vraie notification du minuteur de DeskClock
  affichée, titre « Clock ») ; le clic n'est pas couvert par un test automatique. Pas d'icône par
  application ni d'actions de notification (bulles Win32, sans AppUserModelID).
- Android 17 crée la surface d'une fenêtre côté application (`ViewRootImpl.createSurfaceControl`,
  hors de l'arbre des couches) et la confie à `relayout`. `WindowService` fait comme WMS :
  cadres calculés par le vrai `WindowLayout.computeFrames` du framework (comme
  `DisplayPolicy.layoutWindowLw`), une couche par fenêtre (`WindowState`) sous laquelle la surface
  de l'application est rattachée (`setClientSurface`), placée au cadre, ordonnée par la politique
  d'Android 17 (`getWindowLayerFromTypeLw`), et un voile noir d'alpha `dimAmount` sous une
  fenêtre `FLAG_DIM_BEHIND`, comme `Dimmer` (sans fondu).
- Le pont compose l'arbre des couches comme SurfaceFlinger (parents, positions, alpha, z relatif,
  couches hors de l'arbre, couches de couleur) et présente une image quand un tampon est posté ou
  qu'une transaction change ce qui s'affiche ; matrices depuis le 25 décembre. Non faits : découpes, coins
  arrondis, ombres (le rendu est logiciel, comme un Android sans accélération), flou. Cela se voit dans toute application : les
  dialogues Material 3 ont des coins carrés (RESTE-A-FAIRE §2.3, « Le dessin accéléré »).

Preuves : `e2e-process-toast` (le troisième clic montre « Trois clics ! » centré à 48 dp du bas,
au-dessus de l'activité, sondes sur le « T ») et `e2e-process-toast-end` (le toast disparaît après
2 333 ms : sa fenêtre et sa couche sont retirées, l'activité reste seule), chacun lancé trois fois à
l'identique ; test unitaire `surface_compositor_walks_the_layer_tree`.

**Navigation entre activités vérifiée** (pile du service `activity_task` de l'hôte, poussée le
17 octobre, corrigée le 23) : `startActivity` avec un extra, `onPause` de l'activité courante,
`onCreate`/`onStart`/`onResume` de la nouvelle puis `onStop` de la précédente ; retour par
`finish()` ou par BACK : `onPause`, `onStart`/`onResume` de l'activité précédente, `onStop` et
`onDestroy` de celle qui finit, dans l'ordre d'Android. BACK sur l'activité racine suit
`ActivityClientController.shouldMoveTaskToBack` ; une activité introuvable donne
`START_CLASS_NOT_FOUND` ou `START_INTENT_NOT_RESOLVED` (donc `ActivityNotFoundException`).
Preuves : `e2e-process-nav` (l'écran de détail et son message) et `e2e-process-nav-back` (retour
par le bouton puis par BACK, l'écran principal revient), sur l'exemple `two-screens`, chacun lancé
trois fois. **`startActivityForResult`** (10 décembre) : l'activité qui demande un résultat
(`requestCode` ≥ 0) le reçoit comme dans AOSP — `finishActivity` dépose un `ResultInfo`
(`addResultLocked`), livré par un `ActivityResultItem` avant le `ResumeActivityItem` de sa reprise ;
sans `setResult`, `RESULT_CANCELED` sans données. Comme `resumeTopActivity`, une activité passe à
RESUMED dès que sa reprise est programmée (une activité lancée depuis `onResume` met donc bien la
précédente en pause), et une activité fermée dans son `onCreate`, jamais visible, n'arrête pas
celle d'en dessous. Preuve : e2e `process-result` (exemple `result-demo` : `onActivityResult`
avec `RESULT_OK` et son extra, puis `RESULT_CANCELED`, chacun avant `onResume`), lancé trois fois.
**Modes de lancement et drapeaux d'intention** (10 décembre), comme `ActivityStarter` dans une
seule tâche : `singleTop` et `FLAG_ACTIVITY_SINGLE_TOP` livrent `onNewIntent` à l'activité au
sommet (`NewIntentItem`, résultat attendu annulé) ; `FLAG_ACTIVITY_CLEAR_TOP` et `singleTask`
ferment ce qui est au-dessus de l'instance (`performClearTop`), qui reçoit l'intention ou, en mode
standard sans `SINGLE_TOP`, est recréée ; `NEW_TASK|CLEAR_TASK` vide la tâche ; `REORDER_TO_FRONT`
ramène l'instance devant ; `NO_HISTORY` (drapeau ou `android:noHistory`) ferme l'activité une fois
recouverte ; `FORWARD_RESULT` transmet le résultat attendu (`START_FORWARD_AND_REQUEST_CONFLICT`
avec un `requestCode`). Une intention destinée à une activité arrêtée attend sa reprise. Preuve :
e2e `process-launchmode` (exemple `launchmode-demo`, chaque cas enchaîné par le code), lancé trois
fois. **Un arrêt annoncé en retard n'arrête plus une activité reprise** (2 janvier) : sous charge, une activité ramenée devant
juste après être passée derrière pouvait être détruite, son « arrêt fait » arrivant après sa reprise. `STATE_STOPPING`,
`activityStopped` et `deliverNewIntentLocked` suivent maintenant `ActivityRecord` d'Android 17, et une activité reprise ne cache
que celles qui sont sous elle (1 à 4 passages faux sur 120 avant, 96 justes sur 96 après). **`PendingIntent` d'activité** (10 décembre), comme `PendingIntentRecord.sendInner` : une
intention d'activité est lancée comme par son créateur (`startActivityInPackage`), plusieurs
(`getActivities`) sont empilées et seule la dernière s'affiche, celles d'en dessous démarrant quand
elle se ferme (`startActivitiesInPackage`) ; les drapeaux de lancement de l'expéditeur s'appliquent
(jamais ceux d'accès aux URI) ; `startIntentSenderForResult` passe par
`startActivityIntentSender` et rend le résultat ; une intention de résultat d'activité
(`INTENT_SENDER_ACTIVITY_RESULT`) livre son résultat à l'activité qui l'a créée ; une alarme peut
ouvrir une activité. Preuve : e2e `process-pending` (exemple `pending-demo`), lancé cinq fois. Non
faits : le récepteur de fin de l'expéditeur, les restrictions de démarrage en arrière-plan
(l'application est toujours devant).

**Plusieurs tâches** (10 décembre), comme `ActivityStarter` (`computeLaunchingTaskFlags`,
`getReusableTask`, `recycleTask`) et `Task` : chaque activité appartient à une tâche (id, affinité
de sa racine) ; l'historique global garde les tâches d'un seul bloc, de devant à derrière.
`FLAG_ACTIVITY_NEW_TASK` (forcé sans activité source, depuis une `singleInstance`, et pour
`singleTask`/`singleInstance`) va dans la tâche de même affinité (`android:taskAffinity`, le
paquet par défaut), ramenée devant, ou en ouvre une ; relancer la racine d'une tâche avec la même
intention ne fait que la ramener ; `singleInstance` a sa tâche à elle seule ;
`FLAG_ACTIVITY_MULTIPLE_TASK` ; un résultat demandé d'une tâche à une autre est annulé aussitôt.
`moveTaskToBack` fait revenir la tâche suivante, une tâche vidée laisse place à celle de
derrière ; `getTaskId`, `isTaskRoot`, `isTopOfTask`, `getRunningTasks` (`getTasks`) et
`moveTaskToFront`. Preuve : e2e `process-tasks` (exemple `tasks-demo`), lancé trois fois ; les
e2e d'activités existants inchangés. Non faits : `singleInstancePerTask` (traitée comme
`singleTask`), documents (`documentLaunchMode`, récents), `allowTaskReparenting`,
`clearTaskOnLaunch`, `FLAG_ACTIVITY_LAUNCH_ADJACENT`.

**Dialogues vérifiés** : un `AlertDialog` du framework (mise en page Material
`alert_dialog_material`, coins arrondis, titre, message, boutons) s'ouvre dans sa propre fenêtre,
centrée par le `WindowLayout` du framework, avec le voile de `Dimmer` sous elle (alpha 0,6, le
`backgroundDimAmount` du thème : la fenêtre derrière est à 40 %). « OUI » appelle le
`DialogInterface.OnClickListener` de l'activité et ferme le dialogue ; BACK va au dialogue, qui a
le focus, et l'annule (`Dialog.onKeyUp`) ; le focus revient ensuite à l'activité. La `ScrollView`
du dialogue a demandé les natives de `android.graphics.Interpolator` (fondu des barres de
défilement), portées de `SkiaInterpolator` de HWUI. Preuves : `e2e-process-dialog` (sondes sur le
voile, la surface du dialogue, son titre et « OUI »), `e2e-process-dialog-answer` (« Réponse :
oui », plus de voile), `e2e-process-dialog-back` (annulation, puis BACK atteint l'activité), sur
l'exemple `dialog-demo`, chacun lancé trois fois ; test unitaire
`graphics_interpolator_follows_skia_interpolator`. `PopupWindow` vérifié le 10 décembre (e2e
`process-menu`, exemple `menu-demo`, lancé trois fois) sans rien changer au runtime : un
`PopupMenu` (sous-fenêtre `APPLICATION_SUB_PANEL`, placée sous son ancrage par
`PopupWindow.findDropDownPosition`, ou au-dessus s'il n'y a pas la place, comme sur un téléphone)
où un toucher choisit le deuxième élément, puis le menu d'options dans le débordement de la barre
d'action.

**Rotation et changements de configuration** (10 décembre), comme `DisplayRotation` et
`ActivityRecord.ensureActivityConfiguration` : l'écran tourne quand le capteur le propose (étape
`rotate 0|90|180|270` du script d'entrée) ou pour l'orientation demandée par l'activité du dessus
(`android:screenOrientation`, `setRequestedOrientation`, règles de
`DisplayRotation.rotationForOrientation` d'un téléphone portrait sans `config_allowAllRotations`).
Alors l'écran logique passe en 1920×1080 (`DisplayInfo`, configuration, images composées à la
nouvelle taille), les processus reçoivent `EVENT_DISPLAY_BASIC_CHANGED` et
`ConfigurationChangeItem`, l'activité du dessus est relancée (`ActivityRelaunchItem` puis reprise,
état sauvegardé rendu) ou, si elle déclare ces changements (`android:configChanges`,
`getRealConfigChanged`), reçoit `onConfigurationChanged` (`ActivityConfigurationChangeItem`), et
ses fenêtres leurs nouveaux cadres (`IWindow.resized`) ; une activité arrêtée reçoit les siens en
revenant (relancée avec sa reprise). Preuves : e2e `process-rotation` (exemple `rotation-demo`),
lancé trois fois ; test unitaire `input_scripts_are_parsed_up_front` (`rotate`, touchers dans
l'écran tourné). Les activités translucides ou flottantes (thème `windowIsTranslucent`,
`windowIsFloating`, `windowSwipeToDismiss`, comme `ActivityInfo.isTranslucentOrFloating`) laissent
visible et en pause l'activité dessous depuis le 23 décembre (e2e `process-permission-dialog` :
l'application assombrie derrière le dialogue des permissions, sans `onStop`). Non faits : la fenêtre Windows qui ne change pas de forme (l'image paysage y est encadrée de
bandes), les autres changements (langue, taille de police, mode nuit).

**À savoir pour la suite** :
- dans le bac à sable `/data`, `unlink` et `rename` d'un fichier ouvert suivent Linux (nom libéré
  ou remplacé tout de suite) : sémantique POSIX de NTFS, avec un repli par répertoire caché quand
  elle manque (wine 9 n'a pas `FileDispositionInfoEx`/`FileRenameInfoEx` : sous wine, c'est le
  repli qui est testé ; le chemin POSIX l'est par la CI Windows) ;
- toutes les lectures de temps passent par `runtime/common/clock.h` : une seule horloge monotone
  pour `System.nanoTime`, `SystemClock` et les échéances des attentes. Sur Windows, une attente
  temporisée finit sur un tick d'environ 15,6 ms, et la demande de `timeBeginPeriod(1)` peut être
  ignorée (la CI Windows mesurait 14 ms par attente de 1 ms) : la fin de chaque attente se fait
  donc par pas de 1 ms sur un minuteur haute résolution (`CREATE_WAITABLE_TIMER_HIGH_RESOLUTION`),
  verrou relâché. Vérifié par `threads_timed_waits_are_precise`, qui tourne aussi sur le Windows
  réel de la CI ;
- le lanceur direct `aa.host.Launcher` (J4) n'installe pas `AppCompatCallbacks` comme
  `handleBindApplication` : tous les changements de compatibilité y restent actifs, quelle que
  soit la version cible (`ProcessLauncher`, J5, suit les règles préchargées) ;
- les règles préchargées ne couvrent que `/system/etc/compatconfig` et
  `/system/system_ext/etc/compatconfig`, comme celles de zygote. Les changements déclarés par les
  modules APEX (par exemple ceux de la libcore dans `com.android.art`) ne sont pas lus : le
  `system_server` d'Android les enverrait désactivés à `bindApplication` selon la version cible,
  ici ils restent actifs ;
- la trace `--trace-services` ne liste que les appels du framework aux objets `Binder` de
  l'hôte ; une méthode non implémentée y apparaît avec « (non implémentée) » et renvoie une
  valeur neutre ;
- le message `ERROR_PACKAGE_NOT_FOUND: com.android.scheduling.flags` vient du stockage aconfig :
  seuls les conteneurs `system`, `system_ext` et `product` sont montés. Ceux des APEX restent à
  servir sous `/metadata/aconfig` ;
- parmi les démons de la libcore, seuls le `ReferenceQueueDaemon` et le `FinalizerDaemon` sont
  lancés (à la première collecte qui libère des références) : pas de
  `FinalizerWatchdogDaemon` ni de `HeapTaskDaemon`, et les `SoftReference` sont gardées tant
  qu'il n'y a pas de notion de pression mémoire ;
- la casse Unicode suit les tables du système ; le signe Kelvin (U+212A) ne se replie pas sur `k`.

## microG (G5, démarré le 9 décembre)

Le service `account` (`AccountService`) reprend `AccountManagerService` d'Android 17 :
- comptes dans les deux bases d'`AccountsDb`, avec leurs tables et leurs déclencheurs :
  `/data/system_ce/0/accounts_ce.db` (comptes et mots de passe, jetons, données) et
  `/data/system_de/0/accounts_de.db` (comptes, nom précédent, visibilité). Le VFS monte ces deux
  dossiers de `system_server` par application, comme `/data/system` ;
- authentificateurs trouvés comme `AccountAuthenticatorCache` : services de l'APK qui répondent à
  `android.accounts.AccountAuthenticator`, décrits par leur `<account-authenticator>` lu avec les
  ressources de l'application (`accountType`, libellé, icônes, `customTokens`) ;
- visibilité résolue comme `resolveAccountVisibility` (authentificateur, valeur enregistrée,
  `GET_ACCOUNTS_PRIVILEGED`, applications d'avant O, contacts, clés « legacy »), refus avec les
  messages d'AOSP, `LOGIN_ACCOUNTS_CHANGED`, `VISIBLE_ACCOUNTS_CHANGED` et `ACCOUNT_REMOVED`
  envoyés par le système, écouteurs de `registerAccountListener`, caches d'`AccountManager`
  invalidés comme par `system_server`.

Preuve : e2e `host-services` (section « comptes » : aucun type ni compte pour une application sans
authentificateur, refus d'`addAccountExplicitly`, de `getPassword` et de `getAccountsForPackage`
mot pour mot, `getAccountByTypeAndFeatures` vide, « bind failure », écouteurs) et `host-probe`
(liste des services). Vérifié à la main le 9 décembre, puis **par des e2e le 12 décembre**
(`process-microg-settings` et `process-microg-accounts`, sur l'APK de GmsCore donné par
`AA_MICROG_GMS`) : GmsCore 0.3.x affiche « microG Settings » puis, au toucher,
« Google Accounts » avec « None » et « Add Google account » ; ses deux authentificateurs
`com.google` et `com.google.work` sont trouvés ; Play Store de microG passe
`WorkAppsActivity.onCreate` (qui plantait sur `AccountManager` nul) puis `MainActivity`, qui cherche
les réglages de GmsCore, absent du processus, et se ferme comme sur un téléphone sans GmsCore.

**Sessions d'authentificateur** (ajout du 9 décembre) : `addAccount`, `getAuthToken`,
`confirmCredentials`, `updateCredentials`, `editProperties`, `hasFeatures`, `removeAccount`,
`getAuthTokenLabel` et `isCredentialsUpdateSuggested` suivent `AccountManagerService.Session` :
le service de l'authentificateur est lié (`BIND_AUTO_CREATE`), appelé, sa réponse rendue à
l'appelant (intention vérifiée par `checkKeyIntent`, jeton retiré quand AOSP le retire, code
d'erreur du paquet transformé en `onError`), puis il est délié. `getAuthToken` répond d'abord
avec un jeton enregistré, enregistre celui que l'authentificateur donne et refuse un type de
compte différent ; `removeAccount` ne supprime qu'avec l'accord de `getAccountRemovalAllowed`. Le
`Transport` d'un authentificateur exige `ACCOUNT_MANAGER` de son appelant, `system_server` sur un
téléphone : pendant l'appel d'une session, `checkPermission` l'accorde (et seulement elle) ; ce
que l'authentificateur rappelle garde l'uid de l'application, comme une nouvelle transaction.
Preuve : e2e `process-accounts` (exemple `accounts-demo`, authentificateur décrit par
`res/xml/authenticator.xml`, qu'`apkgen` compile désormais) : type trouvé, compte ajouté et relu,
jeton demandé à l'authentificateur une fois puis lu dans la base, suppression acceptée, plus aucun
compte. Non portés : les paquets de session chiffrés de `startAddAccountSession` et
`startUpdateCredentialsSession` (erreur explicite), le cache des jetons personnalisés,
`GrantCredentialsPermissionActivity` et `ChooseAccountActivity` (écrans du système : erreur
explicite).

**Services liés** (`ActiveServices`, ajout du 9 décembre) : `bindService`/`bindServiceInstance`
comme `bindServiceLocked` (intention explicite, ou implicite limitée au paquet de l'application),
une liaison par intention distincte (`IntentBindRecord`, jeton passé à `scheduleBindService` puis
rendu par `publishService` comme dans Android 17), le `Binder` d'`onBind` donné à toutes les
connexions de l'intention, `BIND_AUTO_CREATE` qui crée le service et le garde tant qu'une
connexion de ce type ou un démarrage le retient, `onUnbind` à la dernière déliaison puis
`onRebind` si demandé (`unbindFinished`), connexions prévenues quand le service s'arrête. Preuve :
e2e `process-bind` (exemple `bind-demo` : création, `onBind` une seule fois pour deux connexions,
`onUnbind` puis `onDestroy` à la dernière déliaison). Non faits : services d'un autre paquet,
`peekService`, groupes et importance des connexions, instances isolées.

Réductions déclarées : un seul processus et une seule application, donc seuls les authentificateurs
de l'APK lancé sont connus (un compte d'un autre type reste dans les bases mais n'est montré à
personne, sans la purge de `validateAccounts`) ; toutes les applications ont l'uid 10000, donc
« même uid que l'authentificateur » se juge au nom du paquet, et les signatures de paquets
différents ne sont jamais comparées ; les deux bases ne sont pas attachées à une seule connexion ;
tables `grants`, `shared_accounts` et `debug_table` absentes ; seul le paquet de
l'authentificateur reçoit des jetons. Plusieurs comptes pour `getAccountByTypeAndFeatures`
demanderaient `ChooseAccountActivity` : erreur `ERROR_CODE_UNSUPPORTED_OPERATION` explicite.

**Services système ajoutés le 9 décembre** (e2e `host-services`, section par service, et
`host-probe` pour la liste), chacun d'après son service d'AOSP, permissions et messages compris :
- `appops` (`AppOpsService`) : depuis le 28 décembre, les opérations des permissions suivent la permission et le
  premier plan (voir « Opérations des permissions ») ; pour les autres, personne ne change de mode sur AnyAndroid (il faut
  `MANAGE_APP_OPS_MODES`), donc chaque opération a son mode par défaut
  (`AppOpsManager.opToDefaultMode`), `MODE_FOREGROUND` valant autorisé pour l'application au
  premier plan ; paquet qui n'est pas celui de l'appelant : mode par défaut pour `checkOperation`,
  `MODE_ERRORED` pour `noteOperation`, `startOperation` et `checkPackage` ;
- `jobscheduler` (`JobSchedulerService`) : validation d'`enforceValidJobRequest` (service existant,
  `BIND_JOB_SERVICE`, `RECEIVE_BOOT_COMPLETED` pour une tâche persistante), espaces de noms,
  150 tâches au plus, remplacement par identifiant, annulations, tâches en attente. Les tâches
  **ne s'exécutent pas** (pas de `JobServiceContext`) et ne survivent pas au processus ;
- `connectivity` (`ConnectivityService`) : un réseau Ethernet connecté (12 décembre ; avant, aucun
  réseau), puisque les sockets du processus atteignent le réseau de l'hôte : netId 100 (premier de
  `NetIdManager`), `NetworkInfo` `ETHERNET` connecté, capacités d'`EthernetNetworkFactory` une fois
  validé (internet, validé, non facturé, non restreint…), interface `eth0`, non facturé, pas de
  proxy, économiseur de données coupé ; demandes et écoutes acceptées avec les contrôles d'AOSP,
  et celles que le réseau satisfait reçoivent `CALLBACK_AVAILABLE` comme
  `callCallbackForRequest` l'envoie (e2e `host-platform`). Depuis le 28 décembre, ce réseau est celui
  du PC et en suit les changements (voir « Le réseau du PC ») ;
- `location` (`LocationManagerService`) : voir « La position » ;
- `deviceidle` (`DeviceIdleController`) : listes d'exemption du système lues dans les fichiers
  `sysconfig` et `permissions` de l'image (`allow-in-power-save`), réduites aux paquets installés ;
  la liste de l'utilisateur ne change qu'avec `DEVICE_POWER` ; le PC ne se met jamais en veille.

**Permissions et services de Self-Check** (ajout du 9 décembre, e2e `host-services`) :
- `permissionmgr.getPermissionInfo` : registre des permissions de la plateforme, lues dans les
  `<permission>` du manifeste de `framework-res` comme `ParsedPermissionUtils.parsePermission`
  (nom, libellé, description, groupe, niveau corrigé par `fixProtectionLevel`, drapeaux restreints
  gardés pour les seules permissions d'exécution, permission d'arrière-plan, `maxSdkVersion`),
  plus celles de l'application ; réponse de `Permission.generatePermissionInfo` (`FLAG_INSTALLED`,
  drapeaux de protection masqués avant O sauf pour les permissions de signature) ;
- `package` connaît le paquet de la plateforme `android` (`framework-res.apk`, uid 1000,
  processus `system`) : `loadLabel` lit les libellés de ses permissions et ressources ;
- `legacy_permission` : `checkDeviceIdentifierAccess` et `checkPhoneNumberAccess` de
  `LegacyPermissionManagerService` (permissions, opérations à leur mode par défaut,
  `verifyCallerCanCheckAccess` et son message) ;
- `crossprofileapps` : un seul utilisateur, aucun profil cible ;
- `uimode` : appareil normal, pas de mode nuit, rien de verrouillé, contraste et inversion par
  défaut.
Vérifié à la main : la section « Permissions granted » de Self-Check affiche les permissions de
microG avec leurs libellés (« Permission to access approximate location only in the
foreground »…). Elles y étaient toutes accordées ; depuis le 23 décembre, les permissions
d'exécution d'une application hors de l'image (microG en est une) partent refusées, voir
ci-dessous.

**Permissions d'exécution** (23 décembre, priorité 10 de RESTE-A-FAIRE) : une permission
dangereuse du registre, demandée par une application qui n'est pas de l'image et vise l'API 23 ou
plus, part refusée (`checkSelfPermission`, `checkPermission`, `checkUidPermission`). Les paquets
de l'image gardent ce qu'ils demandent (approximation des octrois par défaut de
`DefaultPermissionGrantPolicy` et des rôles), une application visant moins que l'API 23 aussi
(sans l'écran de revue). `Activity.requestPermissions` lance le vrai `PermissionController` du
module `com.android.permission` (APEX de l'image, trouvé par `getPermissionControllerPackageName`
comme `getRequiredPermissionControllerLPr`) dans son propre processus ; sa
`GrantPermissionsActivity` affiche sa vraie boîte « Allow … to take pictures and record
video? » ; « While using the app » appelle `grantRuntimePermission`, `setUidMode` de l'opération
et `updatePermissionFlags` (USER_SET), puis l'application reçoit `PERMISSION_GRANTED` dans
`onRequestPermissionsResult` ; « Don't allow » donne `PERMISSION_DENIED`. L'état (accordée,
drapeaux) est celui de `UidPermissionState`, par paquet pour l'utilisateur 0, écrit à chaque
changement dans `/data/misc_de/0/apexdata/com.android.permission/runtime-permissions.xml` (format
de `RuntimePermissionsPersistence`) et relu au démarrage suivant. Services ajoutés ou complétés :
`permissionmgr` (`grantRuntimePermission`, `revokeRuntimePermission`, `getPermissionFlags`,
`updatePermissionFlags`, `getPermissionRequestState` du `PermissionService` du module d'accès
d'Android 17, `shouldShowRequestPermissionRationale`, écouteurs, groupes de permissions lus dans
les `<permission-group>` de `framework-res`), cache `package_info_cache` de chaque processus
invalidé à chaque changement ; `appops` garde les modes posés par `setMode` et `setUidMode`
(détenteurs de `MANAGE_APP_OPS_MODES`) ; services `role` (aucun rôle) et
`ecm_enhanced_confirmation` (rien de restreint) ; `scheduleEnterAnimationComplete` envoyé à
l'activité reprise (sans lui `GrantPermissionsActivity` ignore les touchers). Preuves (vrai
`framework.jar` et vrai `PermissionController`, chacune lancée trois fois) : e2e
`process-permission-dialog` (la boîte sondée au pixel), `process-permission-allow` (fenêtre
verte, « accordée »), `process-permission-restart` (relancée sur les mêmes données : accordée
dès le départ, rien n'est demandé), `process-permission-deny` (fenêtre rouge, « refusée »).
Non fait : les permissions restreintes (SMS, journal d'appels) ne sont pas exemptées par
l'installateur ; ni « Only this time » à durée limitée (session ponctuelle non suivie), ni
révocation qui tue l'application, ni permissions d'arrière-plan ou de position approximative
vérifiées ; les modes d'`appops` ne survivent pas à un redémarrage ; les octrois par défaut des paquets de
l'image ne suivent pas `default-permissions` ni les rôles.

**Fournisseurs de l'application** : `getContentProvider` d'une autorité de l'application répond
comme `ContentProviderHelper` pour un appelant dont le processus peut l'héberger (`canRunHere`) :
les informations sans l'objet, et `ActivityThread` installe sa propre instance ;
`publishContentProviders` enregistre les fournisseurs publiés. Le fournisseur de réglages de
microG est ainsi trouvé au démarrage (plus de « Failed to find provider info » ni de curseur nul
pour `device_profile`), vérifié à la main.

Prochains bloquants de microG, relevés sur la trace :
- « Add Google account » ouvre `LoginActivity`, qui crée une `WebView` : fait le 12 décembre par le
  fournisseur sur WebView2 ([ADR-010](adr/ADR-010-webview-sur-webview2.md), e2e `process-microg-login`) ;
  « Sign in » vérifie ensuite `ConnectivityManager.getActiveNetworkInfo().isConnected()` : fait le
  12 décembre (réseau Ethernet du service `connectivity`), la page de connexion de Google s'affiche ;
- après l'e-mail, la page de Google dialogue avec microG par `window.mm` (fait le 13 décembre :
  interfaces JavaScript dans toutes les frames) puis demande un résultat DroidGuard
  (`getDroidGuardResult`, « minute_maid »). Le service DroidGuard de microG est trouvé et lié
  depuis que `PackageInfo` porte les signatures (`collectCertificates` à la demande) et que
  `resolveService` est implémenté (e2e `host-platform`). Il refuse ensuite le calcul local :
  le réglage « Device Attestation » de microG est désactivé par défaut, comme sur un téléphone, et
  le mode distant de cette version de microG n'est pas implémenté (`DGFallback`) : la page attend.
  Prochaine étape : réglage activé par l'utilisateur, puis le DroidGuard embarqué (machine
  virtuelle de Google téléchargée, code natif : G4) ;
- 13 décembre, réglages activés par l'utilisateur : le checkin réussit (« Registered », après
  `getDeviceConfigurationInfo` et un EGL sans pilote), DroidGuard calcule et la page passe au
  mot de passe ; l'application se figeait ensuite : le service DroidGuard est déclaré dans un
  autre processus (`com.google.android.gms.unstable`) et son appel, fait sur le fil principal,
  attendait une réponse de Volley livrée… sur le fil principal. Un service d'un autre processus
  reçoit désormais ses appels sur un fil de liaison de ce processus (`ProcessBinder`) et un
  appelant sur le fil principal continue d'en servir les messages pendant l'attente, à la place
  du fil principal de l'autre processus (e2e `process-bind`, service `:remote`). Écart connu :
  cette ré-entrance du fil principal de l'appelant n'existe pas sur un téléphone ; les vrais
  processus multiples restent à faire ;
- même jour : après « I agree », la page de Google passe à `#close`, navigation d'ancre que
  microG attend dans `onPageFinished` ; la WebView d'Android (`AwWebContentsObserver`) la
  signale ainsi, WebView2 non : reproduit. **La connexion aboutit** : microG crée le compte
  (`addAccountExplicitly`, `setAuthToken`, `setUserData`), visible dans « Google Accounts »
  (vérifié à la main par l'utilisateur, réseau et identifiants requis) ;
- **Cloud Messaging** (13 décembre, réglage activé par l'utilisateur, vérifié à la main) : sans
  correctif, microG ouvre sa connexion MCS (`mtalk.google.com:5228`, TLS de conscrypt),
  s'identifie (`LoginRequest`, « Logged in »), obtient l'identifiant GCM de GmsCore et tient la
  connexion : l'alarme du heartbeat (`AlarmManager`, 300 s) part, `HeartbeatPing` puis
  `HeartbeatAck` de Google. Pas encore vu : un message poussé vers une application ;
- `netstats` fait le 10 décembre (voir plus bas) ;
- les tâches de `jobscheduler` s'exécutent depuis le 10 décembre (voir « Exécution des tâches »).

**Exécution des tâches** (10 décembre), comme `JobServiceContext` et `JobSchedulerService`
(android-17.0.0_r1) : les heures d'exécution de `JobStatus.createFromJobInfo` (latence minimale,
échéance, fenêtre `[latest - flex, latest]` d'une tâche périodique) ; prête quand son délai est
passé et ses contraintes tenues, ou, non périodique, son échéance passée. Contraintes : en charge et
batterie non faible d'après l'état de batterie diffusé (`SystemBroadcasts`), stockage toujours
suffisant, appareil jamais inactif (l'application est devant), réseau quand celui du service
`connectivity` satisfait la demande de la tâche (`JobParameters.getNetwork` le nomme), déclencheurs de contenu jamais. Une tâche prête est liée comme sur un
téléphone (`bindService` de son `JobService` avec `BIND_AUTO_CREATE`), puis `startJob` avec un
`IJobCallback` : `onStartJob` qui rend false la termine, true attend `jobFinished` ; les travaux
d'`enqueue` sont distribués (`dequeueWork`, le dernier termine la tâche) et complétés ;
l'annulation ou le remplacement l'arrêtent (`onStopJob`, `STOP_REASON_CANCELLED_BY_APP`), la limite
de 10 minutes aussi (`STOP_REASON_TIMEOUT`). À la fin elle est déliée ; `jobFinished(reschedule)`
la replanifie avec son recul (linéaire ou exponentiel, dès 10 s, au plus 5 heures), une tâche
périodique passe à sa fenêtre suivante, les autres sont retirées. `getPendingJobReason` donne la
contrainte qui retient la tâche. Preuve : e2e `process-jobs` (exemple `jobs-demo`, une chaîne où
chaque tâche planifie la suivante), lancé trois fois. Non faits : groupes de veille et quotas,
privilèges des tâches accélérées et lancées par l'utilisateur, déclencheurs de contenu, persistance
(`jobs.xml`), plusieurs utilisateurs.

## Problèmes connus

- **APEX lus en entier (corrigé le 24 décembre)** : `ApexMount` lisait tout le fichier de chaque
  module, même pour n'en connaître que le nom, et décompressait chaque `.capex` dans chaque processus.
  Les modules sont maintenant lus sur place dans l'image (`FileSystem::open_inode`) et les `.capex`
  décompressés sont gardés d'un lancement à l'autre
  ([ADR-005](adr/ADR-005-systeme-de-fichiers-virtuel.md), `--apex-cache`). DeskClock jusqu'à `onResume`,
  trois paires alternées, machine au repos : 7,4, 5,7 et 5,7 s avant, 3,9, 3,8 et 3,9 s après
  (sortie identique) ; 7,9 s au lancement qui remplit le cache.
- **Démarrage (25 décembre)** : DeskClock jusqu'à sa première image, trois paires alternées, machine au
  repos : 3,9 s avant, 1,83 s après ; mémoire engagée au plus haut par ses deux processus : 2 268 Mio
  avant, 1 020 après. Images et sorties identiques avant et après (DeskClock, `basic-activity`,
  `platform-demo`). Détail dans [HANDOFF.md §8.4](HANDOFF.md) ; le processus de l'application préparé pendant
  que `system_server` démarre est décrit par l'[ADR-011](adr/ADR-011-processus-multiples.md) (P6, e2e
  `process-prepared` et `process-prepared-off`). Reste lent : tout ce qui interprète beaucoup de bytecode.

- **Densité (corrigé le 23 octobre)** : jusque-là, la configuration donnée à l'application
  n'avait pas de `densityDpi` : tout était mis en page à 160 dpi (barre d'action de 56 pixels au
  lieu de 147) alors que l'écran annonce 420 dpi. Les images vérifiées au pixel avant cette date
  l'étaient à cette densité ; les sondes des e2e ont été refaites à 420 dpi.
- **CI Windows** : en panne du 23 octobre (le compte GitHub ne démarrait plus les tâches, ce
  n'était pas le code) jusqu'à début décembre ; elle tourne de nouveau et est verte sur `main`
  (exécutions du 9 décembre, dont celle du service `account`). Elle n'a que la configuration
  sans entrées Android ni R8 : le vrai framework se vérifie localement, avec les
  entrées et R8 (61 suites le 9 décembre sous Windows 11 natif).

## Prochaines étapes, dans l'ordre

Le plan de G3 est fixé par [ADR-006](adr/ADR-006-demarrage-applications.md) : pas de
`system_server`, des services système locaux en Java (javac + D8) appelés sans `Parcel`, et les
vrais gestionnaires d'`ActivityThread`.

1. **G3 terminé** le 12 décembre. Hors de G3, le **rendu OpenGL ES** suit
   l'[ADR-014](adr/ADR-014-opengl-es.md) (23 décembre) : GLES sur l'OpenGL du pilote (WGL), sans
   téléchargement. **GL1 fait** : EGL10 (`EGLImpl`) sur des contextes OpenGL 4.3 de profil compatible,
   surfaces en framebuffer relues à `eglSwapBuffers` dans la file de la `Surface`, 190 natives de
   `GLES20` (175 générées depuis le vrai `framework.jar` par `tools/dev/gen_gles.py`, les autres
   écrites à la main : chaînes de version, shaders sans `#version` lus en GLSL ES 1.00, framebuffer
   0, décalages), région transparente des fenêtres (`setTransparentRegionHint`) respectée par le
   compositeur ; e2e `process-gl-triangle` (un `GLSurfaceView` dessine un triangle rouge sur fond
   sarcelle, vérifié au pixel ; sauté sans pilote OpenGL, comme sur la CI) et tests unitaires
   `gl_*`. **GL2 commencé** : `GLES30` (150 natives générées, dont les formes à décalage dans un
   tampon lié reconnues par le générateur, et 15 à la main : tampons projetés par
   `glMapBufferRange` en régions natives émulées, tableaux de `String`, `glFenceSync`,
   `glGetStringi`) et `GLUtils.texImage2D`/`texSubImage2D` ; e2e `process-gl-texture` (contexte
   GLES 3.0, shaders `#version 300 es`, VAO, tampon projeté, texture 2x2 d'un `Bitmap` : une couleur
   par quart d'écran). `EGL14` aussi (même cœur qu'EGL10 : objets `EGLDisplay`, `EGLContext`,
   `EGLSurface` et `EGL_NO_*` créés par `_nativeClassInit`, tableaux à décalage ; e2e
   `process-gl-egl14` : pbuffer relu par `glReadPixels`, surface fenêtre d'un `SurfaceView`).
   `EGL15` et `EGLExt` depuis le 24 décembre (barrières `eglCreateSync` : la création attend le pilote,
   donc toute attente ultérieure, d'un autre fil ou sans contexte, est déjà satisfaite ; affichage de
   plateforme ; heure de présentation acceptée mais sans effet), et la chaîne d'extensions ne nomme plus
   que ce qui a son code. Les 9 classes `GLES*` sont générées avec les vérifications d'AOSP, lues dans
   ses sources (nul, décalage, taille voulue, exception et message) ; un tampon de sommets côté client
   doit être direct et vit tant que le contexte s'en sert ; les tableaux de sommets d'OpenGL ES 1.x
   (`glVertexPointer`…), qui levaient toujours `UnsupportedOperationException`, dessinent ; e2e
   `process-gl-checks`. **GL3 sauf son jeu** (24 décembre) : `libEGL`, `libGLESv2` et `ANativeWindow`
   pour les `.so` x86_64 et arm64 (e2e `process-gl-native`, `-arm64`), puis `NativeActivity` :
   une application sans aucun code Java (`android:hasCode="false"`) dont le fil natif attend dans
   `ALooper_pollOnce` les commandes de l'activité et son `AInputQueue`, lit ses fichiers
   (`AAssetManager`) et sa configuration (`AConfiguration`), dessine en GLES, garde son état à la
   rotation et finit par `ANativeActivity_finish` (e2e `process-native-activity`, `-arm64` : journal et
   six pixels, la même image dans les deux architectures). Le même jour, le reste de ce que `libandroid`
   donne à un jeu simple : `AChoreographer` (images et rappels au rythme de l'écran, sur un fil natif comme
   sur le fil principal), `ASensorManager` d'un appareil sans capteur (les capteurs depuis le 1er janvier), événements passés de Java au natif et
   retour (`AInputEvent_toJava`, `AMotionEvent_fromJava`…). `anyandroid native load`, qui nomme maintenant
   tous les symboles manquants, charge les 38 bibliothèques x86_64 de GmsCore (30 avant), dont WebRTC avec
   `libmediandk` (voir « `libmediandk` pour le code natif »), les 6 de microG, dont Mapbox et OpenCV, et 8 des
   9 du Play Store (la neuvième veut `libdataloader.so`). Aucun vrai jeu essayé. Restent
   `TextureView` (GL2 ; `SurfaceTexture` faite le 25 décembre), ce jeu (GL3). **GL4 fait** le 25 décembre : Gallery2 (e2e `process-gallery-*`)
   et la relecture des images sur un fil à part (voir « Cadence et couches des fenêtres »).
2. **Fin de G2** (réseau, NIO réseau, AF_UNIX, `UnixNativeDispatcher`, `VMDebug` faits) : les
   natives de libcore : toutes liées (Expat, `LinuxWatchService`, `mkfifo` ; fils virtuels désactivés comme dans Android 17)
   (finaliseurs et lecture seule du chargement dynamique de code faits le 9 décembre) ;
   relancer la CI Windows dès que le compte GitHub Actions fonctionne.
3. **G4** : chargeur ELF et bionic, pour les applications avec du code natif (`.so` x86_64), selon l'[ADR-009](adr/ADR-009-couche-native-elf.md).
4. **G5** : microG. Faits : service `account`, services liés, sessions d'authentificateur,
   services `appops`, `connectivity`, `jobscheduler`, `location`, `deviceidle`, fournisseurs de
   l'application, `getPermissionInfo`, `legacy_permission`, `crossprofileapps`, `uimode` (voir
   « microG »), `netstats` et l'exécution des tâches. `WebView` sur WebView2 (ADR-010).
   Réseau Ethernet du service `connectivity` et page de connexion de Google affichée. Ensuite : la
   création du compte après la connexion ; enfin les GApps (le vrai Chromium de l'image reste un objectif de G4).

## Règles que le projet s'impose

Ces règles viennent d'[ADR-002](adr/ADR-002-objectif-gapps.md) et du
[modèle de menaces](security/threat-model.md).

- **Aucun binaire Google ni fichier extrait d'une image Android dans ce dépôt.** L'image système
  AOSP et la libcore extraite restent sur la machine de l'utilisateur.
- Pas de contournement de Play Integrity, SafetyNet ou DroidGuard. Pas d'usurpation d'empreinte
  d'appareil certifié : l'appareil se présente honnêtement comme « AnyAndroid ».
- Les GApps propriétaires sont fournies par l'utilisateur, jamais téléchargées depuis des miroirs.
- Le code Android exécuté est traité comme non fiable. Les objets natifs lui sont présentés comme
  des identifiants bornés, jamais comme des pointeurs, et ses fichiers restent dans un bac à sable.

## Entrées Android (hors dépôt)

`tools/fetch-android-inputs.sh <dossier> [--gms] [--microg]` télécharge et vérifie (SHA-256
publiés par Google, empreintes de l'index F-Droid de microG) la GSI x86_64 officielle d'Android 17
(AOSP et, avec `--gms`, la variante GMS dont il extrait les GApps), extrait la libcore avec
`anyandroid image bootclasspath`, et récupère microG. Rien de tout cela n'entre dans le dépôt.

Mesures G0 sur ces APK réels :

- [GApps d'Android 17](compatibility/gaps-gapps-android17.md) (Play Services 26.22, GSF, Play
  Store 51.8) : 24 715 API distinctes, 1,68 million d'appels ; 14 processus pour GmsCore, UID
  partagé `com.google.uid.shared`, des dizaines de permissions privilégiées, code natif x86_64 ;
- [microG 0.3.17](compatibility/gaps-microg.md) : 14 262 API distinctes, 0,4 million d'appels.

## Compiler et tester

Il faut CMake, Ninja et MinGW-w64 (GCC 15, UCRT). Le SDK Android n'est pas nécessaire : les APK de
démonstration sont générés par `tools/apkgen`.

```bash
cmake -S . -B build -G Ninja -DAA_WARNINGS_AS_ERRORS=ON
cmake --build build
cd build && ctest
```

Les tests G2 et G3 sur la vraie libcore sont facultatifs. Il faut d'abord extraire la libcore d'une
image système AOSP (GSI), hors du dépôt :

```bash
anyandroid image bootclasspath system.img --output <dossier>
cmake -S . -B build -DAA_LIBCORE_DIR=<dossier> -DAA_SYSTEM_IMAGE=<chemin>/system.img
```
