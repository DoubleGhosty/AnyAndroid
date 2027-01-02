package com.anyandroid.tts;

import android.media.AudioFormat;
import java.nio.ByteBuffer;
import java.nio.ByteOrder;

/** Where the samples of a WAV file are and what they are, as SynthesisCallback.start takes it. Nothing is converted. */
final class WavSound {
  private static final int RIFF = 0x46464952, WAVE = 0x45564157, FMT = 0x20746d66, DATA = 0x61746164;
  private static final int FORMAT_PCM = 1, FORMAT_FLOAT = 3, FORMAT_EXTENSIBLE = 0xFFFE;

  final int encoding, channels, sampleRate, frameSize, offset, length;

  /** Throws IllegalArgumentException for what SynthesisCallback does not take. */
  WavSound(byte[] file) {
    ByteBuffer b = ByteBuffer.wrap(file).order(ByteOrder.LITTLE_ENDIAN);
    if (file.length < 12 || b.getInt(0) != RIFF || b.getInt(8) != WAVE) throw new IllegalArgumentException("not a WAV file");
    int format = 0, channels = 0, rate = 0, bits = 0;
    for (int at = 12; at + 8 <= file.length; ) {
      int tag = b.getInt(at), body = at + 8, left = file.length - body;
      long size = b.getInt(at + 4) & 0xFFFFFFFFL;
      if (tag == FMT) {
        if (size < 16 || left < 16) break;
        format = b.getShort(body) & 0xFFFF;
        channels = b.getShort(body + 2);
        rate = b.getInt(body + 4);
        bits = b.getShort(body + 14);
        // WAVEFORMATEXTENSIBLE: the GUID of the format starts with its number.
        if (format == FORMAT_EXTENSIBLE && size >= 40 && left >= 40) format = b.getShort(body + 24) & 0xFFFF;
      } else if (tag == DATA) {
        encoding = format == FORMAT_PCM && bits == 16 ? AudioFormat.ENCODING_PCM_16BIT
            : format == FORMAT_PCM && bits == 8 ? AudioFormat.ENCODING_PCM_8BIT
            : format == FORMAT_FLOAT && bits == 32 ? AudioFormat.ENCODING_PCM_FLOAT : 0;
        if (encoding == 0 || channels < 1 || channels > 2 || rate <= 0) {
          throw new IllegalArgumentException("format " + format + ", " + bits + " bits, " + channels + " channels, " + rate + " Hz");
        }
        this.channels = channels;
        sampleRate = rate;
        frameSize = channels * bits / 8;
        offset = body;
        // One who writes as it goes may have left the size at its greatest.
        int all = (int) Math.min(size, left);
        length = all - all % frameSize;
        return;
      }
      if (size > left) break;
      at = (int) Math.min(body + size + (size & 1), file.length);
    }
    throw new IllegalArgumentException("no sound in it");
  }

  int frames() {
    return length / frameSize;
  }
}
