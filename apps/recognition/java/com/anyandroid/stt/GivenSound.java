package com.anyandroid.stt;

import android.content.Intent;
import android.media.AudioFormat;
import android.os.ParcelFileDescriptor;
import android.speech.RecognizerIntent;
import android.system.ErrnoException;
import android.system.Os;
import android.system.OsConstants;
import android.system.StructPollfd;
import java.io.IOException;

/**
 * The sound an application gives instead of the microphone (RecognizerIntent.EXTRA_AUDIO_SOURCE), a pipe or a file, until its
 * end: 16-bit mono, from 8 to 48 kHz.
 */
final class GivenSound implements Sound {
  private final ParcelFileDescriptor source;
  private final int rate;
  private byte[] bytes = new byte[0];
  /** An odd byte of the last read, at the start of `bytes`. */
  private int kept;

  private GivenSound(ParcelFileDescriptor source, int rate) {
    this.source = source;
    this.rate = rate;
  }

  /** Null when the application gives none. */
  static GivenSound of(Intent intent) throws IOException {
    ParcelFileDescriptor source = intent.getParcelableExtra(RecognizerIntent.EXTRA_AUDIO_SOURCE, ParcelFileDescriptor.class);
    if (source == null) return null;
    int encoding = intent.getIntExtra(RecognizerIntent.EXTRA_AUDIO_SOURCE_ENCODING, AudioFormat.ENCODING_PCM_16BIT);
    int channels = intent.getIntExtra(RecognizerIntent.EXTRA_AUDIO_SOURCE_CHANNEL_COUNT, 1);
    int rate = intent.getIntExtra(RecognizerIntent.EXTRA_AUDIO_SOURCE_SAMPLING_RATE, 16_000);
    GivenSound sound = new GivenSound(source, rate);
    if (encoding == AudioFormat.ENCODING_PCM_16BIT && channels == 1 && rate >= 8_000 && rate <= 48_000) return sound;
    sound.close();
    throw new IOException("son non pris en charge : encodage " + encoding + ", " + channels + " voie(s), " + rate + " Hz");
  }

  @Override
  public int sampleRate() {
    return rate;
  }

  @Override
  public void start() {}

  @Override
  public int read(short[] samples) throws IOException {
    if (bytes.length != 2 * samples.length) bytes = new byte[2 * samples.length];
    try {
      StructPollfd wait = new StructPollfd();
      wait.fd = source.getFileDescriptor();
      wait.events = (short) OsConstants.POLLIN;
      if (Os.poll(new StructPollfd[] {wait}, samples.length * 1000 / rate) == 0) return 0;
      int n = Os.read(source.getFileDescriptor(), bytes, kept, bytes.length - kept);
      if (n <= 0) return END;
      n += kept;
      for (int i = 0; i < n / 2; i++) samples[i] = (short) (bytes[2 * i] & 0xff | bytes[2 * i + 1] << 8);
      kept = n % 2;
      if (kept != 0) bytes[0] = bytes[n - 1];
      return n / 2;
    } catch (ErrnoException e) {
      throw new IOException(e);
    }
  }

  @Override
  public void close() {
    try {
      source.close();
    } catch (IOException e) {
      // Nothing more to do with it.
    }
  }
}
