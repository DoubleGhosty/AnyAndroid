# mp3dec (PacketVideo)

Décodeur MP3 (MPEG-1/2/2.5 Layer III) en virgule fixe, appelé par le `MediaPlayer` et le
`SoundPool` d'AnyAndroid (`framework-bridge/media_decoder.cpp`) comme `C2SoftMp3Dec` appelle
`libstagefright_mp3dec` sur un téléphone.

- **Origine** : la copie d'Android, <https://android.googlesource.com/platform/frameworks/av>,
  `media/module/codecs/mp3dec`, balise `android-17.0.0_r1`. Licence Apache 2.0 :
  [NOTICE](NOTICE), avec l'avertissement sur les brevets de PacketVideo
  ([patent_disclaimer.txt](patent_disclaimer.txt)).
- **Sources** : `include/` et `src/` **sans modification** (sans `src/asm`, l'assembleur ARM,
  ni les tests et le fuzzer). Empreintes SHA-256 (extrait) : `*pvmp3_framedecoder.cpp` `d5d544587c71fe515f2f2749bb6f34d65cdfb755d43cd7022c6d48071f3c054f`, `*pvmp3_decode_header.cpp` `c1fe1a5af1c3ae77e9b4087343d41b0ff060c017b00fa6bb6e79f1f7e2a69b62`, `*pvmp3_tables.cpp` `9ec0c4bcc749c6c7bbc7576d48ddbe72fae74eeb13b4b8c52c1e74601997f6b7`.
- **Compilation** : comme `libstagefright_mp3dec` pour x86 : les 29 sources de `Android.bp`, les
  versions C des quatre fichiers que l'ARM remplace par de l'assembleur, sans les avertissements du
  projet.
- **compat/** (écrit pour AnyAndroid) : `aa_mp3dec_defines.h`, inclus avant chaque source, définit
  `OSCL_UNUSED_ARG(x)` comme l'option `-DOSCL_UNUSED_ARG(x)=(void)(x)` d'AOSP, que CMake ne peut
  pas passer en ligne de commande.
