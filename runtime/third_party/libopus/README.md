# libopus

Décodeur Opus en virgule fixe, appelé par `c2.android.opus.decoder`
(`framework-bridge/media_opus_decoder.cpp`) comme `C2SoftOpusDec` appelle `libopus` sur un téléphone :
`MediaCodec`, `MediaPlayer` et `SoundPool`.

- **Origine** : la copie de libopus d'Android, <https://android.googlesource.com/platform/external/libopus>,
  balise `android-17.0.0_r1` (révision amont `475cbc5d0d13ac81d66f4ba884a7fa0702521b06`, d'après
  [METADATA](METADATA)). Licence BSD (Xiph.Org, Skype, Octasic, Jean-Marc Valin et d'autres) : [COPYING](COPYING) et
  [NOTICE](NOTICE).
- **Fichiers pris** : le décodeur seul, soit 69 des sources C de l'`Android.bp` (`celt/`, `silk/`, `src/`) et les
  en-têtes qu'elles incluent, **sans modification**. Ni l'encodeur, ni les ambisonies
  (`opus_projection_*`), ni l'assembleur ARM, ni les fonctions SSE
  (facultatives : le C seul est compilé). Empreintes SHA-256 de chaque fichier : [SHA256SUMS](SHA256SUMS).
- **Compilation** : virgule fixe, comme l'`Android.bp` pour x86_64 (`-DFIXED_POINT -DUSE_ALLOCA
  -DENABLE_HARDENING -O2 -fno-math-errno`…), sans les avertissements du projet.
