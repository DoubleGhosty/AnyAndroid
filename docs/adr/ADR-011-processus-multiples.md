# ADR-011 — Processus multiples : un processus Windows par `android:process` (G5)

- **Statut** : accepté le 2026-12-18 (étape G5, demandé pour le Play Store).
- **Contexte** : un composant peut déclarer son processus (`android:process=":background"`).
  Sur un téléphone, chaque processus est un processus Linux distinct, créé à la demande par
  `ActivityManagerService` (`startProcessLocked`, fork de zygote) : son propre ART, ses propres
  champs statiques, sa propre `Application` (créée par `bindApplication` avec le nom du
  processus), et les processus ne se parlent que par Binder. AnyAndroid fait tourner tous les
  processus d'une application dans un seul (`ProcessBinder`, fils `<paquet>:main`) : une seule
  `Application`, des statiques partagées. Le vrai Play Store choisit son graphe d'injection selon
  le processus ; ses services de `:instant_app_installer` reçoivent celui du processus principal
  (`ClassCastException: Cannot cast ptd to adil`) et tout le processus meurt avant la première
  image. GmsCore (`:persistent`, `:ui`…) et les autres GApps reposent sur la même règle.
- **Options écartées** : (1) ne pas démarrer les composants des autres processus : rapide et
  léger, mais leurs fonctions disparaissent (mises à jour en arrière-plan, applis instantanées) ;
  (2) plusieurs instances du runtime dans un même processus Windows : l'interpréteur le
  permettrait (`Runtime` est une instance, avec son propre verrou), mais la couche native a de
  nombreux états globaux au processus (tables de poignées `static`, propriétés, VFS, table des
  descripteurs de bionic, `.so` chargées avec leurs globales) : l'isolation serait à refaire à
  la main, sans la garantie du système.

## Décision

1. **Un processus d'Android = un processus Windows** qui exécute `anyandroid.exe` en mode enfant
   (`exec --process <nom> --binder-pipe <canal> …`, mêmes options que le parent : chemin de
   démarrage, image, bac à sable `--data-dir` partagé comme `/data` l'est entre les processus
   d'un téléphone). L'isolation (statiques, descripteurs, `.so`, plantages) vient du système ;
   les processus tournent en parallèle sur des cœurs distincts.
2. **Le premier processus reste aussi `system_server`** dans un premier temps : les services
   système d'AnyAndroid y vivent comme aujourd'hui, avec le processus principal de
   l'application. Un `system_server` séparé est une étape ultérieure, sans changer le transport.
3. **Transport Binder** : un canal nommé Windows en duplex entre chaque enfant et le parent. Un
   message porte une transaction comme le pilote binder : identifiant, poignée cible, code,
   drapeaux (`FLAG_ONEWAY`), uid et pid de l'appelant, octets du `Parcel` (déjà au format de
   libbinder) et sa table d'objets ; puis la réponse. Les binders d'un `Parcel` deviennent des
   poignées (table de nœuds par processus, comme `binder_node`/`binder_ref`) ; à l'arrivée, une
   poignée distante devient un `BinderProxy` (`BinderProxy.getInstance`), un nœud local
   redevient son `Binder`. `transactNative` envoie et attend ; les transactions reçues passent à
   un groupe de fils `binder:<pid>_N` (`Binder.execTransact`), au plus 15 comme libbinder ; un
   fil qui attend une réponse traite les transactions imbriquées qui lui reviennent (rappel du
   service vers son appelant), comme `IPCThreadState::waitForResponse`. Entre deux enfants, le
   parent relaie. `BinderInternal.getContextObject` d'un enfant est le `servicemanager` du parent
   (poignée 0). `Binder.getCallingUid/Pid` sur un fil binder donnent l'expéditeur de la
   transaction.
4. **Mort d'un processus** : la fin du canal signale la mort ; les `linkToDeath` reçoivent
   `binderDied` (`BinderProxy.sendDeathNotice`), `ActivityService` oublie les composants de ce
   processus (`appDiedLocked`) et les relance comme AMS quand on les redemande.
5. **Démarrage** : `ActivityService` démarre le processus d'un composant à la première demande
   (`startProcessLocked`) ; l'enfant exécute `ActivityThread.main`, s'attache
   (`attachApplication` avec son `IApplicationThread`, un `BinderProxy` côté parent) et reçoit
   `bindApplication` avec son nom de processus, puis `scheduleCreateService`,
   `scheduleReceiver`, `scheduleInstallProvider`… comme sur un téléphone.
6. **Descripteurs dans un `Parcel`** (`ParcelFileDescriptor`) : un fichier du VFS passe par son
   chemin, son mode et sa position et se rouvre à l'arrivée ; une socket par
   `WSADuplicateSocket` ; les tubes ensuite.

## Jalons

- **P1** : un enfant démarre, se relie au parent par le canal et répond (e2e).
- **P2** : transactions Binder entre processus : `servicemanager` du parent vu de l'enfant,
  `BinderProxy`, binders dans les `Parcel`, identité de l'appelant, transactions imbriquées et
  `oneway` (e2e : un service système appelé depuis l'enfant, un rappel de l'enfant vers le
  parent).
- **P3** : `ActivityService` démarre le processus d'un service (`startService`, `bindService`,
  tâches de `JobScheduler`), `bindApplication` avec son nom, mort et relance (e2e sur un APK
  d'exemple avec un service `:remote`).
  *Fait le 19 décembre derrière l'option `exec --processes` (désactivée par défaut tant que P4
  n'a pas rendu les parcours de GmsCore à leur état d'un seul processus), avec les fournisseurs
  d'un autre processus (publication attendue) et, avancés de P4, les descripteurs dans les
  `Parcel` et la mémoire partagée d'`ApplicationSharedMemory` en mapping Windows nommé.*
- **P4** : diffusions vers un récepteur d'un autre processus, `CursorWindow` entre processus,
  WebView dans un enfant, fichiers et sockets dans les `Parcel`, verrous SQLite entre processus
  (les verrous du VFS de SQLite sont aujourd'hui internes au processus) ; puis `--processes` par
  défaut.
  *Fait le 19 décembre : diffusions, `CursorWindow`, fichiers ordinaires, service
  `webviewupdate` (la WebView d'un enfant), et en chemin `AndroidKeyStore` dans chaque enfant et
  l'identité de l'expéditeur à travers les binders locaux ; le parcours d'ajout de compte de
  GmsCore passe en quatre processus (e2e `process-gmscore-add-account-processes`). Terminé le
  même jour : tubes et sockets (socket Winsock dupliquée pour le destinataire), verrous SQLite
  et mémoire WAL en mappings nommés, délai de livraison des diffusions. Écarts : pas d'ashmem
  général (grande `CursorWindow` copiée), état AF_UNIX non transporté, ANR seulement
  journalisé. Processus séparés par défaut le même jour (`exec --single-process` pour l'ancien
  mode), après le service `permission_checker`, la priorité inférieure des enfants (groupe
  d'arrière-plan) et `PROCESSORS` pour les tests à plusieurs processus.*
- **P5** : le Play Store, ses services de `:background` et `:instant_app_installer` dans leurs
  processus, jusqu'à l'écran « Sign in » (e2e avec sondes de pixels).
  *Fait le 19 décembre : e2e `process-playstore-sign-in` (quatre processus, écran « Google Play
  — Sign in » sondé au pixel). Son usage demande GmsCore lancé à côté du Play Store : hors de
  cet ADR, qui ne traite que les processus d'une même application.*
- **P6** : le processus principal préparé d'avance (25 décembre 2026). Windows n'a pas de `fork`, donc
  pas de zygote ; mais Android sait aussi préparer un processus avant de savoir qui il sera (USAP,
  `Zygote.usapMain`). Dès que l'APK est lu, le premier processus lance `exec --prepared` pendant que
  `system_server` démarre. Ce processus :
  - monte le système de fichiers de l'appareil (`vfs::make_device_vfs`), démarre la libcore et le
    framework, installe les fournisseurs AndroidKeyStore, puis fait un par un les préchargements de
    `ZygoteInit.preload` (`Typeface`, `Resources.preloadResources`, fournisseurs JCA) tant qu'on ne lui a
    pas dit qui il est (`ChildProcess.nativeIdentified`) : ensuite, l'application attend ;
  - reçoit son identité sur le canal (trame `kIdentity` : nom, APK, uid), charge l'APK, monte ses données
    (`vfs::mount_application`), puis continue comme tout enfant.

  Rien de ce qui précède l'identité ne dépend du paquet ni de l'uid. Le chargeur de classes système a « . »
  pour chemin, comme sous zygote. La liste `/system/etc/preloaded-classes` (18 652 lignes) n'est pas
  suivie : sans image à partager, charger ces classes coûterait plus que l'attente. Un seul processus est
  préparé, pour le premier demandé (le principal, à priorité normale) ; les suivants démarrent comme avant,
  à priorité réduite. Si le processus préparé meurt ou ne répond pas, un autre est démarré, avec un
  avertissement au journal. `--no-prepared` rend le comportement précédent.
  *Preuve : e2e `process-prepared` et `process-prepared-off` (mêmes sorties et mêmes pixels), unitaire
  `vfs_mounts_the_application_later` ; repli vérifié à la main en tuant le processus préparé, à sa création
  puis pendant sa préparation. DeskClock jusqu'à sa première image : 2 203 à 2 453 ms sans, 1 817 à 1 929 ms
  avec (cinq paires alternées).*
- Ensuite : préparer aussi les processus suivants (un processus inoccupé garde sa mémoire).

## Conséquences

- Fidèle à Android : statiques, `Application` et plantages par processus.
- Coût : chaque processus démarre son runtime et le framework (temps et mémoire ; le principal le fait
  pendant que `system_server` démarre, P6) ; un appel
  entre processus coûte une copie et un aller-retour sur le canal.
- `ProcessBinder` et les fils `<paquet>:main` disparaissent pour les composants de
  l'application quand P3 est fait ; ils restent pour les paquets système hébergés jusqu'à ce
  que ceux-ci aient aussi leurs processus.
