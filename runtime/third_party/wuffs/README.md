# Wuffs

Décodeur GIF, appelé par `SkWuffsCodec` ([Skia](../skia/README.md)) comme sur un téléphone :
`BitmapFactory`, `ImageDecoder` et `AnimatedImageDrawable`.

- **Origine** : la copie de Wuffs d'Android,
  <https://android.googlesource.com/platform/external/wuffs-mirror-release-c>, balise `android-17.0.0_r1`
  (révision amont `bf9dab31e512c194872ab02b3d44b72457bd578b`, d'après [METADATA](METADATA)). Licence Apache 2.0 :
  [LICENSE](LICENSE).
- **Fichiers pris** : le fichier C de la version 0.3, `release/c/wuffs-v0.3.c`, qui tient lieu
  d'en-tête aussi, **sans modification**. Empreintes SHA-256 : [SHA256SUMS](SHA256SUMS).
- **Compilation** : les définitions de l'`Android.bp`, qui ne gardent que les modules `BASE`, `GIF` et `LZW`,
  sans les avertissements du projet.
