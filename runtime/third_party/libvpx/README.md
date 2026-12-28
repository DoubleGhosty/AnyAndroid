# libvpx

Décodeurs VP8 et VP9, appelés par `c2.android.vp8.decoder` et `c2.android.vp9.decoder`
(`framework-bridge/media_vpx_decoder.cpp`) comme `C2SoftVpxDec` appelle `libvpx` sur un téléphone.

- **Origine** : la copie de libvpx d'Android, <https://android.googlesource.com/platform/external/libvpx>,
  balise `android-17.0.0_r1` (libvpx 1.15.2, révision amont `d168454ecd099805c675d4a98c66f4891373302a`, d'après
  [METADATA](METADATA)). Licence BSD (les auteurs du projet WebM, [AUTHORS](AUTHORS)) : [LICENSE](LICENSE),
  [NOTICE](NOTICE) et [PATENTS](PATENTS).
- **Fichiers pris** : les décodeurs seuls, soit 71 des sources C de `libvpx_generic_c_srcs` (`Android.bp`), les 23 de
  `vpx_dsp/x86` et `vp9/common/x86` dont ils se servent et qui sont en C (fonctions intrinsèques, de SSE2 à AVX2), et les
  en-têtes qu'elles incluent, **sans modification**. Ce sont les fichiers que l'édition de liens demande : ni les encodeurs,
  ni ce qui ne sert qu'à eux (`fwd_txfm`, `sad`, `variance`, `quantize`…). Empreintes SHA-256 de chaque fichier :
  [SHA256SUMS](SHA256SUMS) (hors `config`).
- **Compilation** : `-O3` comme l'`Android.bp`, sans les avertissements du projet, dans la configuration `config/x86_64`.
- **`config/x86_64` n'est pas celle d'Android**, dont la plupart des fonctions sont en assembleur (`.asm`), qui demande
  nasm. [generate.py](config/x86_64/generate.py) l'écrit à partir d'elle : les versions en C avec fonctions intrinsèques
  sont gardées, choisies selon le processeur comme sur un téléphone ; les autres fonctions restent celles de
  `config/generic`. [subpixel_x86.c](config/x86_64/subpixel_x86.c), **écrit pour ce projet**, donne les filtres que ces
  versions prennent à l'assembleur. Tous donnent les octets du C (`media_video_filters`, `unit-video-0`, `unit-video-0x3f`).
- **Ce que l'assembleur apporterait** : VP8, dont toutes les fonctions x86 sont en assembleur, est décodé en C ; en VP9, la
  prédiction intra de 8 bits et les copies le sont aussi. `VPX_SIMD_CAPS=0` dans l'environnement ramène tout au C.
