# libwebp

Décodeur, démultiplexeur et encodeur WebP, appelés par `SkWebpCodec` et `SkWebpEncoder`
([Skia](../skia/README.md)) comme sur un téléphone : `BitmapFactory`, `ImageDecoder`,
`AnimatedImageDrawable` et `Bitmap.compress`.

- **Origine** : la copie de libwebp d'Android, <https://android.googlesource.com/platform/external/webp>,
  balise `android-17.0.0_r1` (version amont 1.6.0, révision `4fa21912338357f89e4fd51cf2368325b59e9bd9`, d'après
  [METADATA](METADATA)). Licence BSD (Google) : [COPYING](COPYING), [NOTICE](NOTICE) et la concession de
  brevets [PATENTS](PATENTS).
- **Fichiers pris** : les sources C que l'`Android.bp` compile pour `libwebp-decode` et `libwebp-encode`
  (`sharpyuv/`, `src/dec`, `src/demux`, `src/dsp`, `src/enc`, `src/mux`, `src/utils`) et les en-têtes qu'elles
  incluent, **sans modification**. Ni les variantes ARM et MIPS (`*_neon.c`, `*_msa.c`, `*_mips*.c`), ni
  `anim_decode.c` (Skia compose les images lui-même), ni les outils. Empreintes SHA-256 de
  chaque fichier : [SHA256SUMS](SHA256SUMS).
- **Compilation** : les drapeaux de l'`Android.bp` pour x86_64 (`-O2 -DWEBP_SWAP_16BIT_CSP -DWEBP_USE_THREAD`…),
  sans les avertissements du projet. Les fichiers `*_sse41.c` et `*_avx2.c` sont compilés chacun pour leur jeu
  d'instructions et choisis à l'exécution par `VP8GetCPUInfo`, comme sur Android ; GCC n'alignant pas
  la pile à 32 octets sous Windows (bogue 54412), les déplacements AVX alignés sont assemblés en
  déplacements non alignés (`-Wa,-muse-unaligned-vector-move`), comme pour Skia.
