package com.anyandroid.stt;

import android.content.AttributionSource;
import android.content.Context;
import android.content.ContextParams;
import android.media.AudioFormat;
import android.media.AudioRecord;
import android.media.MediaRecorder;
import java.io.IOException;

/**
 * The microphone, for the application that asked: with a context that names it, as RecognitionService.onStartListening says, the
 * application is the one that records (its permission, the indicator), and this service its proxy.
 */
final class MicrophoneSound implements Sound {
  private static final int RATE = 16_000;

  private final Context context;
  private final AttributionSource caller;
  private AudioRecord record;

  MicrophoneSound(Context context, AttributionSource caller) {
    this.context = context;
    this.caller = caller;
  }

  @Override
  public int sampleRate() {
    return RATE;
  }

  @Override
  public void start() throws IOException {
    int least = AudioRecord.getMinBufferSize(RATE, AudioFormat.CHANNEL_IN_MONO, AudioFormat.ENCODING_PCM_16BIT);
    if (least <= 0) throw new IOException("AudioRecord.getMinBufferSize : " + least);
    try {
      record = new AudioRecord.Builder()
          .setContext(context.createContext(new ContextParams.Builder().setNextAttributionSource(caller).build()))
          .setAudioSource(MediaRecorder.AudioSource.VOICE_RECOGNITION)
          .setAudioFormat(new AudioFormat.Builder().setSampleRate(RATE).setChannelMask(AudioFormat.CHANNEL_IN_MONO)
              .setEncoding(AudioFormat.ENCODING_PCM_16BIT).build())
          .setBufferSizeInBytes(Math.max(least, RATE))  // half a second
          .build();
      record.startRecording();
    } catch (UnsupportedOperationException | IllegalArgumentException | IllegalStateException | SecurityException e) {
      throw new IOException("AudioRecord : " + e, e);
    }
    if (record.getRecordingState() != AudioRecord.RECORDSTATE_RECORDING) throw new IOException("AudioRecord.startRecording");
  }

  @Override
  public int read(short[] samples) throws IOException {
    int n = record.read(samples, 0, samples.length);
    if (n < 0) throw new IOException("AudioRecord.read : " + n);
    return n;
  }

  @Override
  public void close() {
    if (record != null) record.release();
  }
}
