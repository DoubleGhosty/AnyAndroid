# libhevc

Décodeur H.265, appelé par `c2.android.hevc.decoder` (`framework-bridge/media_hevc_decoder.cpp`) comme
`C2SoftHevcDec` appelle `libhevcdec` sur un téléphone.

- **Origine** : la copie de libhevc d'Android, <https://android.googlesource.com/platform/external/libhevc>,
  balise `android-17.0.0_r1` (libhevc 1.7.0, révision amont `25a7fafb00c7236c4ff2d6a1c2da8cc1e1af6688`, d'après
  [METADATA](METADATA)). Licence Apache 2.0 (Ittiam Systems) : [LICENSE](LICENSE) et [NOTICE](NOTICE).
- **Fichiers pris** : le décodeur seul (`libhevcdec` de l'`Android.bp` pour x86_64), soit 84 sources C et les en-têtes
  qu'elles incluent, **sans modification**. Empreintes SHA-256 de chaque fichier : [SHA256SUMS](SHA256SUMS).
- **Compilation** : comme l'`Android.bp` pour x86_64, avec les fonctions SSSE3 et SSE4.2 (`-O3 -msse4.2 -mno-avx
  -DDEFAULT_ARCH=D_ARCH_X86_SSE42`…), sans les avertissements du projet. Un processeur x86_64 sans SSE4.2
  ne peut donc pas l'exécuter, comme pour Android.
