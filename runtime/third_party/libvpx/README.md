# libvpx

Décodeurs VP8 et VP9, appelés par `c2.android.vp8.decoder` et `c2.android.vp9.decoder`
(`framework-bridge/media_vpx_decoder.cpp`) comme `C2SoftVpxDec` appelle `libvpx` sur un téléphone.

- **Origine** : la copie de libvpx d'Android, <https://android.googlesource.com/platform/external/libvpx>,
  balise `android-17.0.0_r1` (libvpx 1.15.2, révision amont `d168454ecd099805c675d4a98c66f4891373302a`, d'après
  [METADATA](METADATA)). Licence BSD (les auteurs du projet WebM, [AUTHORS](AUTHORS)) : [LICENSE](LICENSE),
  [NOTICE](NOTICE) et [PATENTS](PATENTS).
- **Fichiers pris** : les décodeurs seuls, soit 71 des sources C de `libvpx_generic_c_srcs` (`Android.bp`) et les en-têtes
  qu'elles incluent, **sans modification**. Ce sont les fichiers que l'édition de liens demande : ni les encodeurs, ni ce
  qui ne sert qu'à eux (`fwd_txfm`, `sad`, `variance`, `quantize`…). Empreintes SHA-256 de chaque
  fichier : [SHA256SUMS](SHA256SUMS).
- **Compilation** : `-O3` comme l'`Android.bp`, sans les avertissements du projet, dans la configuration
  `config/generic` (C seul). Android compile pour x86_64 la configuration `config/x86_64`, dont l'assembleur (`.asm`)
  demande nasm ou yasm.
