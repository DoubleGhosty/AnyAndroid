# Tremolo

Décodeur Vorbis en virgule fixe, appelé par le `MediaPlayer` d'AnyAndroid
(`framework-bridge/media_decoder.cpp`) comme `C2SoftVorbisDec` appelle `libvorbisidec` sur un
téléphone : sonneries, alarmes et sons Ogg de l'image système et des applications.

- **Origine** : la copie de Tremolo d'Android, <https://android.googlesource.com/platform/external/tremolo>,
  balise `android-17.0.0_r1`, soit Tremolo **0.07** corrigé par AOSP (`README`,
  `README.version`). Licence BSD (Xiph.org, Pinknoise Productions) : [NOTICE](NOTICE).
- **Sources** : les treize fichiers C de `libvorbisidec` (`Android.bp`) et leurs en-têtes, dans
  `Tremolo/`, **sans modification**. Empreintes SHA-256 : `bitwise.c` `0061f39a117670d6c899ef7fae4e781316d8c60a0a96f3ca7727fac94cee6986`, `codebook.c` `cbe101b22e9f3674b53425ff34ba52584253819995db741966b9b46a3ed55830`, `dsp.c` `2467302e59c33f5ce7569ff692ef335f465f05859094d77cc9f794a98c081663`, `floor0.c` `e0db25c34502a03325db47a81afb06cecc6327ff851e90c6db46696eeac8f899`, `floor1.c` `b18f3b05ecf0d5606de198e86ded3b12340ccbb286609868b10e2932083f1fa9`, `floor_lookup.c` `cb3a4d1a1de7e4303b7fe55b8b7e1bbbf5c9abe4f1adb57368b06f1292956a1b`, `framing.c` `180589fc6ed4e447bbccc4e39dbfab077e73a861490a555d3f49055540a419c9`, `mapping0.c` `7cb477cbb052b04caa0dd03fe15e7287d854ea277649a2dd96f920695e40d59a`, `mdct.c` `bbe8c46fa7dd9f3a7c2ac77798bef8096baaf29e22482ef64bfc2d76f16cc3cc`, `misc.c` `5432ad77a8b217af87583a654ec87d5b05049b561181ab0758492e5dfe860684`, `res012.c` `b7c4601b503d47eb092cb252396b191a8731dada11438d4bf603803108c36e08`, `treminfo.c` `c6fa488aaaa1141dc12b19a2d6d6f837001a4faa0ff6008742d9fd8da4de77d6`, `vorbisfile.c` `dfb6d120b9fa8dba01352a38cf9a3b740949cc2fe483573cae44e92f0f5e9d25`.
- **Compilation** : comme `libvorbisidec` pour x86 (`-DONLY_C`, sans l'assembleur ARM), avec les
  cflags d'AOSP (`-O2 -D_GNU_SOURCE -funsigned-char`), sans les avertissements du projet.
- **compat/** (écrit pour AnyAndroid) : ce que MinGW n'a pas et que les sources incluent :
  `<endian.h>` de bionic (petit-boutiste), `<log/log.h>` de liblog (`ALOGE` sur stderr) et
  `<_G_config.h>` (les types que `os_types.h` attend de GCC sous `_WIN32`, plus `ogg_uint8_t` que
  la branche Android reçoit de `config_types.h`).
