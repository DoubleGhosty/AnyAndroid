# Assets of sound-demo

`tone.mp3.hex`: an MP3 written as hexadecimal text (the repository keeps no binary files);
apkgen decodes it into `assets/tone.mp3`, stored without compression as aapt stores media files.
It is one second of a 440 Hz sine at 44.1 kHz, mono, 64 kb/s, with an ID3v2 tag and a Xing/Info
frame, made by:

    ffmpeg -f lavfi -i "sine=frequency=440:duration=1:sample_rate=44100" -ac 1 -b:a 64k \
      -id3v2_version 3 -metadata title="AnyAndroid" tone.mp3
