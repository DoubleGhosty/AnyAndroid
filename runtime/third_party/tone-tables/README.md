# Les sons de `ToneGenerator`

Les 131 sons du téléphone d'Android (touches, tonalité, occupé, bips) : fréquences, durées, répétitions, et ceux que
onze pays remplacent. `runtime/framework-bridge/tone_generator.cpp` les joue.

- **Origine** : `platform/frameworks/av`, <https://android.googlesource.com/platform/frameworks/av>, balise
  `android-17.0.0_r1`, `media/libaudioclient/ToneGenerator.cpp` (SHA-256
  `4b7c92f7c336c7f0e7bd92e2fb488bfc4964924a1d3a6ee5534d83d5c23c0118`) et `include/media/ToneGenerator.h` (SHA-256
  `71b2e1ac8351f892dee50e088293387ac6dee0171c6a5f03539641c28a5e6d58`). Licence Apache 2.0 : [NOTICE](NOTICE).
- **Modifié** : mêmes nombres, même ordre (celui des constantes `TONE_*`) ; les énumérations sont remplacées par leurs
  valeurs, et le programme qui les jouait n'y est pas.
