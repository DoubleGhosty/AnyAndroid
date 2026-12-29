# opencore-amr (PacketVideo)

Codecs de parole AMR en virgule fixe : l'encodeur et le décodeur AMR NB (3GPP TS 26.073) et le décodeur AMR WB
(3GPP TS 26.173), appelés par `c2.android.amrnb.decoder`, `c2.android.amrwb.decoder` et `c2.android.amrnb.encoder`
(`framework-bridge/media_amr_decoder.cpp`, `media_amr_encoder.cpp`) comme `C2SoftAmrDec` et `C2SoftAmrNbEnc` appellent
`libstagefright_amrnbdec`, `libstagefright_amrwbdec` et `libstagefright_amrnbenc` sur un téléphone.

- **Origine** : la copie d'Android, <https://android.googlesource.com/platform/frameworks/av>, dossiers
  `media/module/codecs/amrnb` (`common`, `dec`, `enc`) et `media/module/codecs/amrwb/dec` (ici `amrwb-dec`), balise
  `android-17.0.0_r1`. Licence Apache 2.0 : [NOTICE](NOTICE), le même pour les quatre, avec l'avertissement sur les
  brevets de PacketVideo ([patent_disclaimer.txt](patent_disclaimer.txt)).
- **Fichiers pris** : les 189 sources de leurs `Android.bp` et leurs en-têtes, **sans modification**. Empreintes SHA-256 de
  chaque fichier : [SHA256SUMS](SHA256SUMS). Ne sont pas repris : les essais, les fuzzers, les quatre en-têtes
  d'assembleur ARM (`basic_op_arm*.h`, `pvamrwbdecoder_basic_op_*armv5.h`), que rien n'inclut ici, et `negate.cpp`,
  absent des `Android.bp`.
- **À nous** : `CMakeLists.txt` et `compat/` : les options `OSCL_*` des `Android.bp`, que CMake ne peut pas toutes passer en
  ligne de commande, et la macro de liblog qu'emploie `a_refl.cpp` (sans effet).
- **Compilation** : `-O2`, sans les avertissements du projet. Android compile le décodeur WB de sorte qu'un dépassement
  d'entier signé arrête le processus du codec ; ici il boucle (`-fwrapv`), pour que le programme ne s'arrête pas sur un
  fichier abîmé.
- **Symboles** : beaucoup sont en C, avec des noms très courants (`add`, `sub`, `shr`, `lsp`, `table`…). Comparés avec
  `nm` le 29 décembre 2026 à ceux de toutes les bibliothèques du projet et de MinGW : aucun en commun. À refaire en
  ajoutant une bibliothèque. Les dossiers d'en-têtes (`add.h`, `copy.h`, `mode.h`…) ne sont donnés qu'aux deux fichiers
  du pont qui appellent la bibliothèque.
- **Absent** : l'encodeur AMR WB, qui est une autre bibliothèque (VisualOn).
