# ADR-012 — Plusieurs applications ensemble : les processus des autres paquets (G5)

- **Statut** : accepté le 2026-12-19 (étape G5, demandé pour le Play Store après l'ADR-011 P5).
- **Contexte** : sur un téléphone, une application parle sans cesse à d'autres : le Play Store
  lie une quinzaine de services de GmsCore (`phenotype.service.START`, `clearcut`,
  `BIND_SHARED_PREFS`, `checkin`, `c2dm`…), lit ses fournisseurs (`com.google.android.gsf.gservices`,
  `com.google.settings`) et lui demande d'ajouter un compte (`AccountManager.addAccount`, dont
  l'authentificateur `com.google` est GmsCore). Chaque paquet tourne dans ses propres processus,
  avec son uid, démarrés par `ActivityManagerService` à la demande. AnyAndroid lance une seule
  application (`exec <apk>`) : depuis l'ADR-011 ses processus sont séparés, mais un service
  implicite d'un autre paquet est « not found » (« Phenotype.API is not available on this
  device »), un service explicite d'un paquet de l'image tourne dans le processus de
  l'application, et les fournisseurs des paquets de l'image y sont hébergés sur un fil propre
  à leur paquet (`systemProvider`). Toucher « Sign in » dans le Play Store ne fait rien.
- **Options écartées** : (1) héberger le code des autres paquets dans le processus de
  l'application, comme les fournisseurs aujourd'hui : un seul `Application` par processus
  (l'erreur que l'ADR-011 a levée), des statiques partagées entre paquets, l'uid du code
  deviné par chargeur de classes ; (2) un « appareil » complet dès maintenant (pilote binder,
  `servicemanager` et `system_server` en processus séparés) : le transport de l'ADR-011 suffit,
  le premier processus restant `system_server`.

## Décision

1. **Un paquet de l'image a ses processus, comme l'application** : avec les processus séparés
   (le défaut), un composant d'un autre paquet tourne dans le processus Windows de son
   `android:process`, démarré à la demande par `ProcessList` avec l'APK de ce paquet lu dans
   l'image (`exec image:<chemin> --uid <uid>`) et l'uid que `PackageService` lui a donné.
   `attachApplication` le lie par `bindApplication` avec l'`ApplicationInfo` de son paquet et
   ses fournisseurs (`queryContentProviders` par uid).
2. **Les composants suivent** : services (implicites avec paquet, explicites ; seuls les
   exportés pour un autre uid, comme `queryIntentServices`) et fournisseurs (publiés par le
   processus de leur paquet, attendus comme ceux de l'ADR-011). L'appelant les atteint par
   Binder, avec son uid. Les récepteurs déclarés des autres paquets ne reçoivent toujours rien
   (ils ne sont pas cherchés aujourd'hui) : les livrer démarrerait un processus par paquet pour
   chaque diffusion implicite exemptée (`BOOT_COMPLETED` à toutes les applications de l'image
   GMS), un choix à mesurer en M1 bis.
3. **Ce qui reste du premier processus** : `system_server` (ses services, `SettingsProvider`) et
   l'application lancée. Avec `--single-process`, rien ne change : les autres paquets restent
   hébergés comme avant.

4. **M1 restreint (décidé le 2026-12-20)** : un fournisseur d'un autre paquet n'est publié par le
   processus de ce paquet que si ce paquet en fait déjà tourner un (démarré pour un service :
   GmsCore pour le Play Store) ; sinon il reste hébergé dans le premier processus comme avant.
   Raison : nos processus se distinguent par leur nom seul, alors qu'Android les distingue par
   nom et uid ; les applications de l'image partagent des noms avec celle qu'on lance
   (Contacts et ContactsProvider : `android.process.acore`), et déplacer tous les fournisseurs
   cassait huit tests (Contacts, DeskClock, Messaging, son). Risque accepté : un même fournisseur
   peut exister deux fois si on le demande avant que son paquet tourne puis après. La suite,
   **M1 bis**, identifie les processus par nom et uid puis déplace tous les fournisseurs.

## Jalons

- **M1** : services et fournisseurs des autres paquets dans leurs processus. Preuve :
  le Play Store lié aux services de GmsCore (plus de « Phenotype.API is not available »), e2e
  sur le vrai Play Store et le vrai GmsCore de l'image.
  *Fait le 20 décembre (restreint, point 4) : e2e `process-playstore-gmscore`. En route : liaison
  avec l'`ApplicationInfo` du paquet, services non exportés visibles du seul même uid, autorités
  données en ressource, `<uses-library>` et ABI des paquets de l'image, processus mort au
  démarrage relancé, service relancé à la mort de son processus, fichiers passés par poignée
  Windows dupliquée, `System.exit` d'un fil quelconque qui finit le processus, authentificateurs
  de tous les paquets, permissions d'un uid partagé, `getPkgList` du processus appelant.*
- **M1 bis** : processus identifiés par nom et uid ; tous les fournisseurs des autres paquets
  dans leurs processus ; récepteurs déclarés des autres paquets.
  *Fait le 22 décembre pour les processus et les fournisseurs : `ProcessList` connaît un
  processus par sa clé `nom#uid` (`ProcessRecord`) ; Contacts et ContactsProvider, de même nom
  `android.process.acore`, ne se confondent plus. Tout fournisseur d'un autre paquet est publié
  par le processus de ce paquet, démarré au besoin (plus d'hébergement dans le premier
  processus). Les huit tests cassés le 20 décembre passent, après ce qu'il a fallu pour faire
  tourner MediaProvider (module APEX) dans son propre processus : son APK lu dans l'APEX
  (`exec image:/apex/…`, aussi `image cat`), les imports de ses bibliothèques (libc++ du
  module, leveldb, libfuse : variantes `*_l`, sémaphores, `writev`, `nftw`, `basename`,
  `__cxa_thread_atexit_impl`, API de liblog d'Android 11, `libstatssocket`, déroulement C++ qui
  termine le processus faute de dérouleur ELF, `splice` et `posix_spawn` refusés), les
  attributs étendus `user.*` (flux NTFS de remplacement, MediaProvider y garde l'UUID de sa
  base) et `Class.getFields`/`getField`, qui ignoraient les champs des interfaces (les colonnes
  `@Column` de `MediaStore` lues par `ProjectionHelper`), et la fonction SQL `REGEXP` de
  l'extension ICU de SQLite, intégrée à celle d'Android (MediaProvider exclut avec elle ses
  fichiers en attente ; « no such function: REGEXP » sinon). Preuves : test unitaire
  `bionic_media_provider_imports`, e2e `host-sqlite` (REGEXP : correspondance entière, motif de
  MediaProvider, NULL), DeskClock (alarmes, sonnerie) et `process-sound` avec MediaProvider dans
  son processus. Le même jour, les récepteurs déclarés des autres paquets : une diffusion pour
  un autre paquet (son composant, ou son paquet par `setPackage`) est livrée dans le processus de
  ce paquet, démarré pour elle (sauf la plateforme) ; preuve : e2e `process-bind-other-receiver`
  (bind-demo diffuse vers l'`AlarmInitReceiver` exporté de DeskClock, qui la reçoit dans son
  processus, uid 10069). Écart déclaré : les diffusions implicites exemptées des limites
  d'arrière-plan (`BOOT_COMPLETED`…) ne vont qu'à l'application lancée ; les livrer à toutes celles
  de l'image démarrerait un processus pour chacune.*
- **M2** : activités dans un autre processus (fenêtres d'un enfant composées par le premier
  processus : mémoire graphique partagée entre processus). Preuve : « Sign in » du Play Store
  ouvre le parcours d'ajout de compte de GmsCore (e2e avec sondes de pixels).
  Constat du 22 décembre : les activités des paquets de l'image sont aujourd'hui hébergées dans
  le processus de l'application ; « Sign in » ouvre ainsi le parcours de GmsCore jusqu'à
  `PreAddAccountActivity` (« Checking info… »), qui attend un signal de checkin que GmsCore
  donne en mémoire dans son propre processus : l'activité doit tourner chez son paquet.
  Étapes :
  - **M2a, surfaces entre processus** : un `SurfaceControl` passe dans un `Parcel` (identifiant
    de couche) ; les tampons d'une couche vivent en mémoire partagée nommée (l'enfant dessine,
    le premier processus compose, comme le `BufferQueue` partagé avec SurfaceFlinger) ; les
    `SurfaceControl.Transaction` d'un enfant s'appliquent à l'arbre de couches du premier
    processus par un service de composition. Preuve : une fenêtre ajoutée par un processus
    enfant (`WindowManager.addView` depuis le service `:remote` de bind-demo) visible à l'écran,
    sondée au pixel.
    *Fait le 22 décembre : les changements d'une transaction deviennent des opérations
    (`LayerOp` : setter, couche, valeurs) appliquées par une seule fonction ; un enfant crée ses
    couches dans une plage d'identifiants à lui, les annonce au premier processus, lui envoie
    les opérations de ses transactions et chaque image (pixels dans deux mappings nommés en
    alternance) par une trame `kSurface` du canal ; `SurfaceControl` et `Transaction` passent
    dans un `Parcel` (identifiant, opérations) ; à la mort d'un enfant ses couches quittent
    l'arbre ; un `InputChannel` reçu d'un autre processus est valide mais muet jusqu'à M2b.
    Preuve : e2e `process-bind`, fenêtre verte du service `:remote` sondée au pixel.*
    *Depuis le 25 décembre : trois images par mapping, échangées par une opération atomique (aucune lue
    pendant qu'elle est écrite), et composées sur place ; une trame n'annonce une image que si la précédente
    a été prise. Un processus annonce aussi qu'il tient une couche d'un autre (`kLayerHeld`) et qu'il n'a plus
    rien d'une couche (`kLayerReleased`) : elle part comme dans SurfaceFlinger, quand personne ne la tient et
    qu'elle n'a pas de parent. Preuve : e2e `process-nav-layers`.*
  - **M2b, entrées** : `InputChannel` entre processus (paire de sockets, comme sur Android).
    Preuve : un toucher sur cette fenêtre reçu par l'enfant.
    *Fait le 22 décembre, sans socket : le répartiteur reste dans le premier processus. Un
    `InputChannel` lu dans un `Parcel` d'un autre processus garde son propriétaire ; quand son
    `InputEventReceiver` s'attache, l'enfant l'annonce (ATTACH) et le répartiteur lui envoie dès
    lors les événements de cette connexion (trame `kInput`, avec son numéro de séquence et le
    cadre de la fenêtre pour reconstruire le `MotionEvent`). L'enfant les lit sur son Looper
    comme ici (lots et chaînes compris) et renvoie la fin de chacun (FINISHED, traité ou non,
    abandonné) ; DETACH ou la mort de l'enfant vident l'attente. Les identifiants de connexion
    portent le pid. Preuve : e2e `process-bind-touch`, un appui sur la fenêtre de `:remote`
    déclenche son écouteur, qui la peint en bleu (sondes).*
  - **M2c, activités d'un processus de l'application** : `ActivityTaskService` lance une
    activité dans le processus de son `android:process` (`LaunchActivityItem` vers le fil de ce
    processus). Preuve : une activité `:remote` de bind-demo affichée et touchée.
    *Fait le 22 décembre : chaque `ActivityRecord` garde le fil (`IApplicationThread`) de son
    processus ; une activité de l'application dont l'`android:process` diffère du processus
    principal attend que ce processus soit démarré et attaché (`ProcessList.whenAttached`), puis
    toutes ses transactions (lancement, pause, reprise, arrêt, destruction, résultats, nouvelles
    intentions, configuration, relance) y vont ; la configuration globale va à chaque processus
    qui a une activité ; la mort du processus retire ses activités de l'historique. L'activité
    initiale reste dans le premier processus quel que soit son `android:process`. Chaque enfant
    enregistre le journal du cycle de vie (`Looper.setObserver`, juste après `BIND_APPLICATION`)
    et publie les textes de ses vues pour les sondes (`ProcessDebug`, `aa.debug:<processus>`).
    `InputManagerService` garde un écouteur de périphériques par pid, comme AOSP (une seconde
    application dans un autre processus se tuait sur « already registered »). Preuves : e2e
    `process-bind-activity` (`RemoteActivity` de `:remote`, sondée orange puis violette après un
    appui reçu là-bas) et `process-bind-activity-back` (BACK la termine dans `:remote`, retour à
    l'activité du premier processus) ; dans le vrai GmsCore, `GoogleSettingsActivity` et tout le
    parcours d'ajout de compte (`AccountPickerActivity` jusqu'à `PreAddAccountActivity`) tournent
    désormais dans `com.google.android.gms.ui`, comme sur un téléphone (`process-gmscore-settings`
    et `process-gmscore-add-account` ; il a fallu `getAccountTypesWithManagementDisabledAsUser`
    du service `device_policy`), et l'écran « FCM Diagnostics » y est lu (`net-gmscore-fcm`).
    Les activités des autres paquets restent dans le premier processus (M2d).*
  - **M2d, activités des autres paquets** : idem dans le processus de leur paquet. Preuve :
    « Sign in » du Play Store mène à `MinuteMaidActivity` de GmsCore.
    *Fait le 22 décembre : une activité d'un autre paquet (sauf celles de la plateforme,
    `android`, et du processus `system`) est lancée dans le processus de son `android:process`,
    démarré avec l'APK et l'uid de ce paquet comme ses services (M1), au lieu d'être hébergée dans
    le premier processus (`preparePackage` sauté). Preuves : e2e `process-playstore-add-account`
    (« Sign in » du vrai Play Store mène, dans les processus de GmsCore, à
    `PreAddAccountActivity`, en `--system-server`) ; vu à la main, jusqu'à la page de connexion de
    Google (`MinuteMaidActivity` : « Sign in », champ « Email or phone ») sans une mort de
    processus ; `process-contacts-default-account` : l'activité de Settings tourne dans le
    processus de Settings (uid système), le test attend son démarrage.*
  - **M2e, `system_server` séparé** : l'application lancée devient un processus comme les
    autres ; une application qui se relance ne termine plus l'exécution.
    *Fait le 22 décembre, sur option (`exec --system-server`) : le premier processus est lié
    comme le paquet de la plateforme (`android`, processus `system`, comme `systemMain`) et
    n'exécute aucun code de l'application ; son processus principal est un enfant démarré par
    `ProcessList`, où l'activité initiale est lancée (dans son propre `android:process`) ; ses
    services, récepteurs et fournisseurs y passent comme ceux des autres processus. À la mort d'un
    processus, ses activités restent dans l'historique et celle du dessus est relancée dans un
    nouveau (`appDiedLocked`) ; seules trois morts de suite avant qu'elle soit revenue
    (`activityResumed`) la retirent, comme une boucle de plantages. Les services qui lisaient les
    ressources de l'`Application` du premier processus (authentificateurs, adaptateurs de
    synchronisation) prennent celles du paquet concerné. Preuves : e2e `process-bind-system-server`
    (tout le scénario de bind-demo dans des enfants), `process-bind-self-restart` (une activité qui
    tue son processus à sa première création est recréée dans un nouveau, sondée) et
    `process-gmscore-add-account` en `--system-server`, revenu à CODE 0 ; vu à la main, le parcours
    va jusqu'à `MinuteMaidActivity` sans une mort de processus. **Par défaut depuis le même jour**
    (`--app-in-system-server` garde l'ancien mode, `--single-process` aussi) : les sondes
    (`--probe`) tournent dans le processus de l'activité du dessus (`ProcessDebug`, transaction
    PROBE ; `endFromProbe` y passe par le service `aa.launcher` du premier processus) ;
    `--until-resumed` attend que ce processus ait dessiné son image (transaction DRAWN) ;
    `--wall-clock` est transmis aux enfants (décalage `--wall-clock-offset`) ; `TaskInfo.token`
    porte un `WindowContainerToken` par tâche (le `Parcel` vers un autre processus le demande) ;
    « activité au premier plan » est écrit par le processus de l'application, sur son fil
    principal à la fin de la reprise (`onActivityPostResumed`), à peu près où le premier processus
    l'écrivait quand il était celui de l'application : écrit par `system_server`, son ordre avec
    les lignes de l'application variait d'une exécution à l'autre ; une activité terminée dans
    son `onCreate`, jamais reprise, n'en a plus. Le résumé audio
    (`--audio-summary`) ne compte que le premier processus : ses deux tests gardent l'ancien mode.*
- **M3** : le Play Store connecté à un compte Google (vérifié à la main, identifiants et réseau
  requis).

## Conséquences

- Plus de mémoire et de démarrage : chaque paquet appelé démarre un runtime (sans zygote) ; un
  processus inutilisé n'est pas encore arrêté (ActivityManager le tue selon sa mémoire).
- Les tests qui hébergeaient les fournisseurs des paquets de l'image (Contacts, Agenda,
  DocumentsUI…) passent par des processus séparés : plus fidèle, plus lent.
