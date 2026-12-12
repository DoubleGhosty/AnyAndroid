# ADR-010 — WebView sur WebView2 de Windows (G5)

- **Statut** : accepté le 2026-12-12 (étape G5 ; écart assumé à la règle « le vrai code
  d'Android »).
- **Contexte** : la connexion à un compte Google de microG (`LoginActivity`) affiche la page de
  connexion de Google dans une `WebView`. Le fournisseur de WebView d'Android 17 est le Chromium
  de l'image (`/system/product/app/webview/webview.apk`), dont `libwebviewchromium.so` x86_64
  pèse 176 Mo. Mesuré le 12 décembre avec `anyandroid native load` : il lui manque 358 symboles
  (175 de libc/libm : signaux, `sem_*`, `eventfd`, `timerfd`, `fork`/`execve`, propriétés
  système… ; 183 des bibliothèques NDK de la plateforme : `libbinder_ndk`, AAudio, MediaNdk,
  `AHardwareBuffer`, `AImageReader`, `AMotionEvent`, `ALooper`, `AFont`), puis il faudrait le
  service `webviewupdate`, le chargement avec RELRO et faire tourner Chromium (rendu dans le
  processus, mémoire partagée, rendu qui suppose un GPU). Windows fournit un Chromium complet :
  le runtime WebView2 (Edge), installé avec Windows 11.

## Décision

1. **Un fournisseur de WebView de l'hôte** : `WebViewFactory` reçoit un
   `WebViewFactoryProvider` d'AnyAndroid (DEX d'hôte), dont chaque `WebViewProvider` pilote une
   instance WebView2. `android.software.webview` est déclaré seulement quand WebView2 est
   utilisable ; sinon l'appareil reste sans WebView, comme aujourd'hui.
2. **Rendu hors écran** : chaque WebView2 vit dans une fenêtre Win32 cachée de la taille de la
   vue, sur un fil dédié (WebView2 exige un fil STA avec sa boucle de messages) ; l'image est
   lue (`CapturePreview`) et dessinée dans le canevas Android de la vue (`onDraw`). L'échelle
   (`RasterizationScale`) suit la densité de l'appareil : un pixel CSS vaut un dp, comme dans la
   WebView d'Android.
3. **Ce que la WebView d'Android expose** est traduit vers WebView2 : `loadUrl`, `loadData`,
   `evaluateJavascript`, `addJavascriptInterface` (objet COM `IDispatch` ajouté au script, appels
   synchrones vers Java comme le pont Java de Chromium), `WebViewClient` (début et fin de page,
   `shouldOverrideUrlLoading`), `WebChromeClient` (titre, progression), réglages utilisés,
   cookies, entrées tactiles et texte.
4. **Le SDK** : l'en-tête `WebView2.h` (licence BSD de Microsoft) est copié dans
   `runtime/third_party/webview2` ; le chargeur `WebView2Loader.dll` reste hors du dépôt (aucun
   binaire dans le dépôt), donné par `AA_WEBVIEW2_LOADER` (environnement de l'hôte), sinon
   cherché à côté de `anyandroid.exe` ; `tools/fetch-android-inputs.sh --webview2` le télécharge. Il vient du paquet NuGet `Microsoft.Web.WebView2` (version et
   SHA-512 notées dans le README de `third_party/webview2`).

## Conséquences

- Les pages web sont rendues par Edge et non par le Chromium de l'image : version de moteur,
  agent utilisateur et comportements de détail différents de ceux d'un téléphone ; le rendu est
  une copie d'image (pas de composition GPU), donc plus lent qu'une WebView native.
- Les données web (cookies, stockage) d'une application vivent dans le dossier hôte de son bac à
  sable (`webview2`, à côté de `data`), que l'application ne voit pas : ce sont les fichiers
  d'Edge, pas ceux de Chromium pour Android.
- Le vrai Chromium de l'image reste un objectif distinct : les symboles qu'il réclame servent
  aussi à Cronet et aux GApps (G4).
