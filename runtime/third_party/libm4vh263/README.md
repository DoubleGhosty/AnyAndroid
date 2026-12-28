# m4v_h263

Décodeur MPEG-4 partie 2 (profil simple) et H.263 de PacketVideo, appelé par `c2.android.mpeg4.decoder` et
`c2.android.h263.decoder` (`framework-bridge/media_mpeg4_decoder.cpp`) comme `C2SoftMpeg4Dec` appelle
`libstagefright_m4vh263dec` sur un téléphone.

- **Origine** : <https://android.googlesource.com/platform/frameworks/av>, dossier
  `media/module/codecs/m4v_h263/dec`, balise `android-17.0.0_r1`. Licence Apache 2.0 : [NOTICE](NOTICE).
- **Fichiers pris** : les 23 sources de son `Android.bp`, leurs en-têtes et `include/`, **sans modification**.
  Empreintes SHA-256 de chaque fichier : [SHA256SUMS](SHA256SUMS). L'encodeur (`enc/`) n'est pas repris.
- **À nous** : `CMakeLists.txt` et `compat/log/log.h`, les deux macros de liblog que le code emploie (sans effet).
- **Compilation** : `-O2`, sans les avertissements du projet. Android la compile de sorte qu'un dépassement d'entier
  signé arrête le processus du codec ; ici il boucle (`-fwrapv`), pour que le programme ne s'arrête pas sur un
  fichier abîmé.
