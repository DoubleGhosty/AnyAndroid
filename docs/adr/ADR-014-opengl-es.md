# ADR-014 : OpenGL ES sur l'OpenGL du pilote de Windows

- **Statut** : accepté, en cours (23 décembre 2026 ; GL1 fait le même jour : e2e `process-gl-triangle`)
- **Étape** : hors des étapes G0-G5 (STATUS, « Prochaines étapes » : le rendu GPU des applications)

## Contexte

Le rendu d'AnyAndroid est logiciel (ADR-008 : le framework dessine par Skia, HWUI remplacé).
Les applications qui dessinent elles-mêmes par le GPU n'affichent rien : `GLSurfaceView`
(Gallery2 de la GSI), `TextureView` alimentée par OpenGL ES, les jeux par `NativeActivity`, Mapbox
dans GmsCore, les moteurs (Unity, Godot, libGDX, cocos2d-x). Aujourd'hui `eglGetDisplay` rend
`EGL_NO_DISPLAY` (`framework_egl.cpp`), comme Android sans pilote.

Trois voies ont été examinées :

1. **ANGLE** (OpenGL ES 2/3 et EGL sur Direct3D 11, BSD) : conforme et éprouvé, mais il faut le
   télécharger ou le construire (Edge et WebView2 l'intègrent à `msedge.dll`, sans `libGLESv2.dll`
   à charger ; vérifié sur la version 159 de WebView2). Un téléchargement est une décision de
   l'utilisateur.
2. **Un GLES logiciel** (SwiftShader GLES, Mesa llvmpipe) : à télécharger aussi, et lent.
3. **GLES sur l'OpenGL de bureau du pilote** (WGL) : les pilotes Windows (NVIDIA, AMD, Intel)
   donnent OpenGL 4.6 ; OpenGL 4.3 contient `ARB_ES3_compatibility` et `ARB_ES2_compatibility`,
   qui acceptent les shaders `#version 300 es` et `#version 100` tels quels. L'API GLES 3.0 est
   presque un sous-ensemble de l'OpenGL 4.3 de profil compatible : la plupart des fonctions passent
   telles quelles, par `wglGetProcAddress`.

## Décision

La voie 3, sans téléchargement :

1. **EGL sur WGL** : un contexte OpenGL 4.3 (ou plus) de profil compatible par contexte EGL, créé
   sur une fenêtre cachée du fil ; une surface EGL (fenêtre, pbuffer) est un framebuffer de
   l'hôte (FBO), dont l'image est relue à chaque `eglSwapBuffers` (`glReadPixels`, sur un fil à part
   depuis GL4) dans la file de tampons de la surface Android (`BLASTBufferQueue`) : le compositeur
   (`framework_surface.cpp`) la compose comme les autres couches. Les contextes partagés,
   `eglMakeCurrent` par fil et les configurations (RGBA8888, RGB565, profondeur 24, gabarit 8,
   MSAA 4) suivent EGL 1.5.
2. **GLES 2.0 et 3.0 par des fonctions minces** : chaque entrée GLES appelle celle du pilote ; les
   écarts connus sont traités au passage (formats internes non dimensionnés, `GL_BGRA`,
   précisions des shaders, `glGetString` qui rend la chaîne d'un pilote GLES, extensions filtrées
   à celles de GLES, `GL_OES_*` courantes). Un shader est passé tel quel au pilote (compatibilité
   ES) ; un pilote qui le refuse donne son journal à `glGetShaderInfoLog`, comme sur Android.
3. **Liaisons Java** : les natives de `android.opengl.EGL14`, `EGL15`, `GLES20`, `GLES30`,
   `GLES31` (centaines de méthodes statiques) sont **générées** depuis leurs signatures du vrai
   `framework.jar` (outil `tools/dev/gen_gles.py`) avec les règles de `android_opengl_GLES20.cpp`
   (tableaux avec décalage, tampons directs, `IllegalArgumentException` des tailles). Depuis le
   24 décembre 2026, l'outil lit ces vérifications, leurs tailles et leurs messages dans les
   sources C++ d'AOSP (`core/jni/android_opengl_*.cpp`, `com_google_android_gles_jni_*.cpp`) au lieu
   de les deviner ; les natives qu'AOSP refuse lui-même lèvent la même exception. Un tampon direct
   dont le pilote garde l'adresse (`glVertexAttribPointer`, tableaux d'OpenGL ES 1.x) est retenu
   jusqu'à ce qu'un autre le remplace ou que son contexte finisse. Les barrières d'EGL 1.5 et
   d'`EGL_KHR_fence_sync` attendent le pilote à leur création (`glFinish`) : n'importe quel fil,
   avec ou sans contexte, peut ensuite les attendre, et elles sont déjà signalées.
4. **Bibliothèques natives** : `libEGL.so`, `libGLESv2.so`, `libGLESv3.so` des shims de bionic
   exposent les mêmes fonctions aux `.so` x86_64 et arm64. Fait le 24 décembre 2026
   (`gles_native.cpp`) : environ 560 fonctions `gl*` et `egl*`, générées par
   `tools/dev/gen_gles_native.py` depuis les noms de `framework.jar` et les prototypes de `glext.h`,
   et `ANativeWindow`. Les classes Java et les `.so` partagent un seul cœur EGL (`egl_core.cpp`) et
   un seul passage vers le pilote (`gles_host.cpp`), où vivent les différences entre OpenGL ES et
   l'OpenGL de bureau : framebuffer 0 et `GL_BACK`, extensions, formats BGRA, demi-flottants et ETC1,
   virgule fixe d'ES 1.x. La table de signatures prévue pour l'arm64 est inutile : le traducteur passe
   les registres entiers, flottants et la pile sans connaître la fonction (ADR-013).
5. **Sans GPU** (Windows Server de la CI, bureau à distance sans pilote) : l'OpenGL de Windows n'est
   que le 1.1 de GDI ; `eglGetDisplay` garde alors le comportement actuel (pas de pilote) et les
   tests se marquent sautés, comme ceux de Media Foundation.

ANGLE reste possible plus tard derrière la même interface (chargement de `libEGL.dll` et
`libGLESv2.dll` à la place des fonctions minces) si l'utilisateur accepte son téléchargement.

## Jalons

- **GL1** : EGL sur WGL et GLES 2.0 par `android.opengl` ; un échantillon `GLSurfaceView` dessine un
  triangle coloré, affiché par le compositeur et vérifié au pixel (e2e, sauté sans GPU).
- **GL2** : GLES 3.0 et les extensions courantes ; textures depuis des `Bitmap` (`GLUtils`) ;
  `TextureView` et `SurfaceTexture` alimentées par OpenGL. `SurfaceTexture` faite le 25 décembre 2026
  (`framework_surface_texture.cpp`, e2e `process-surface-texture`), alimentée aussi par un `Canvas` et par les codecs.
  `GL_TEXTURE_EXTERNAL_OES` est `GL_TEXTURE_2D` pour le pilote (`gles_host.cpp`) : l'image est copiée dans la
  texture à `updateTexImage`, là où Android lie le tampon du producteur, et les deux cibles d'une unité n'en
  font qu'une. `TextureView` demande le rendu matériel des vues (ADR-006) : une décision à prendre.
- **GL3** : `libEGL.so`/`libGLESv2.so` pour le code natif x86_64 puis arm64 ; `NativeActivity` et
  `native_app_glue` ; un jeu d'F-Droid qui dessine en GLES. Fait le 24 décembre 2026, sauf le jeu :
  les natives de `NativeActivity` et d'`InputQueue` sont des fonctions JNI de l'hôte
  (`NativeRegistry::bind_jni`), appelées sans le verrou du runtime comme celles d'un `.so`. Un rappel
  de l'activité peut ainsi attendre le fil de l'application, ce que fait `native_app_glue`, pendant
  que ce fil se sert du runtime (`framework_native_activity.cpp`).
- **GL4** : Gallery2 de la GSI affichée (e2e `process-gallery-*`) et relecture sans retenir l'application : faits
  le 25 décembre 2026. Une surface a trois tampons de couleur ; `eglSwapBuffers` pose une barrière et passe
  au suivant ; un fil par contexte, avec un contexte OpenGL qui partage ses objets, attend la barrière, lit
  l'image et la poste, dans l'ordre. Pas de PBO : lus à l'échange suivant, ils retardent chaque image d'un
  échange, et la dernière n'arrive jamais si l'application s'arrête de dessiner ; il faut aussi sauver et
  rendre l'état de l'application à chaque image.

## Conséquences

- Le rendu dépend du pilote de la machine : les écarts entre pilotes OpenGL de bureau et un GLES
  conforme (précision, extensions) peuvent faire varier l'image d'une machine à l'autre ; les
  sondes de pixels des tests prennent des zones de couleur franche.
- La relecture de chaque image coûte une copie GPU → CPU (environ 8 Mio par image 1080x1920). Depuis GL4,
  elle ne prend plus que 0,05 à 0,2 ms du fil de l'application, au lieu de 9,1 ; 60 images par seconde en
  plein écran sont tenues sur une scène presque vide. Un vrai jeu n'a pas été mesuré.
- Vulkan n'est pas couvert (Android 17 l'exige des jeux récents) : `vk_swiftshader.dll` de
  WebView2 ou le Vulkan du pilote seraient une décision suivante.
