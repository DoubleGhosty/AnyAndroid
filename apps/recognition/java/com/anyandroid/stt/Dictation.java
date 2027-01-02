package com.anyandroid.stt;

import aa.host.HostRecognizers;
import android.content.Context;
import android.content.Intent;
import android.os.Bundle;
import android.os.Handler;
import android.os.RemoteException;
import android.os.SystemClock;
import android.speech.RecognitionService;
import android.speech.RecognizerIntent;
import android.speech.SpeechRecognizer;
import android.util.Log;
import java.io.IOException;
import java.util.ArrayList;
import java.util.Arrays;
import java.util.Collections;
import java.util.Locale;

/**
 * One sentence, from startListening to its results or its error. A thread hands the sound to the recognizer and reads what it
 * understands; the application is only told from the main thread, in order, and nothing after the end or a cancellation.
 */
final class Dictation implements Runnable {
  private static final String TAG = "RecognizerService";

  private static final int CHUNK_MS = 100;
  /** Without a sound for so long: ERROR_SPEECH_TIMEOUT. */
  private static final int NO_SPEECH_MS = 5_000;
  /** The sound stops being captured so long after the end of the speech, when the recognizer has still not answered… */
  private static final int AFTER_SPEECH_MS = 2_000;
  /** …and after so long a speech. */
  private static final int LONGEST_MS = 60_000;
  /** What the recognizer may then take to finish. */
  private static final int FINISH_MS = 20_000;
  private static final int DEFAULT_RESULTS = 5;
  /** The level applications draw goes from -2 to 10 (the usual scale: Android sets none), for -50 to -10 dB of full scale. */
  private static final float LEAST_RMS = -2, MOST_RMS = 10, LEAST_DB = -50, MOST_DB = -10;

  private interface Call {
    void run() throws RemoteException;
  }

  private final Context context;
  private final Handler main;
  private final Intent intent;
  private final RecognitionService.Callback callback;
  private final boolean partials;
  private volatile boolean stopped, cancelled;
  // Main thread.
  private boolean begun, ended, over;

  Dictation(Context context, Handler main, Intent intent, RecognitionService.Callback callback) {
    this.context = context;
    this.main = main;
    this.intent = intent;
    this.callback = callback;
    this.partials = intent.getBooleanExtra(RecognizerIntent.EXTRA_PARTIAL_RESULTS, false);
  }

  static String language(Intent intent) {
    String tag = intent.getStringExtra(RecognizerIntent.EXTRA_LANGUAGE);
    return tag != null && !tag.isEmpty() ? tag : Locale.getDefault().toLanguageTag();
  }

  boolean isOf(RecognitionService.Callback other) {
    return callback == other;
  }

  void begin() {
    if (!cancelled) new Thread(this, "dictation").start();
  }

  /** No more sound; what was heard is still recognized. */
  void stop() {
    stopped = true;
  }

  /** The thread sees it within {@link #CHUNK_MS}, and lets go of the microphone. */
  void cancel() {
    cancelled = true;
  }

  @Override
  public void run() {
    int error;
    try {
      error = dictate();
    } catch (HostRecognizers.StartException e) {
      Log.w(TAG, "reconnaissance impossible : " + e.getMessage());
      error = e.status == HostRecognizers.NO_SUCH_LANGUAGE ? SpeechRecognizer.ERROR_LANGUAGE_NOT_SUPPORTED
          : e.status == HostRecognizers.UNAVAILABLE ? SpeechRecognizer.ERROR_LANGUAGE_UNAVAILABLE
          : SpeechRecognizer.ERROR_SERVER;
    } catch (IOException e) {
      Log.w(TAG, "son : " + e.getMessage());
      error = SpeechRecognizer.ERROR_AUDIO;
    }
    if (error != 0) fail(error);
  }

  /** The error, or 0 once the results are told or all is cancelled. */
  private int dictate() throws IOException, HostRecognizers.StartException {
    try (Sound given = GivenSound.of(intent);
         Sound sound = given != null ? given : new MicrophoneSound(context, callback.getCallingAttributionSource())) {
      String tag = Languages.match(HostRecognizers.list(), language(intent));
      if (tag == null) return SpeechRecognizer.ERROR_LANGUAGE_NOT_SUPPORTED;
      int most = Math.max(1, intent.getIntExtra(RecognizerIntent.EXTRA_MAX_RESULTS, DEFAULT_RESULTS));
      try (HostRecognizers.Session session = HostRecognizers.start(tag, sound.sampleRate(), partials, most)) {
        if (cancelled) return 0;
        sound.start();
        tell(() -> callback.readyForSpeech(new Bundle()));
        return listen(sound, session);
      }
    }
  }

  private int listen(Sound sound, HostRecognizers.Session session) {
    short[] samples = new short[sound.sampleRate() * CHUNK_MS / 1000];
    long start = SystemClock.elapsedRealtime(), finishBy = 0;
    long read = 0, heardAt = -1, quietAt = -1;
    boolean capturing = true;
    while (!cancelled) {
      if (capturing) {
        int n;
        try {
          n = stopped ? Sound.END : sound.read(samples);
        } catch (IOException e) {
          Log.w(TAG, "son : " + e.getMessage());
          return SpeechRecognizer.ERROR_AUDIO;
        }
        if (n > 0) {
          session.write(samples, n);
          float level = level(samples, n);
          tell(() -> callback.rmsChanged(level));
        }
        read += n == 0 ? samples.length : Math.max(n, 0);
        // A file is read faster than it lasts, and the recognizer is behind; a slow PC captures less than the time that passes.
        long now = Math.min(read * 1000 / sound.sampleRate(), SystemClock.elapsedRealtime() - start);
        if (n == Sound.END || (heardAt < 0 && now >= NO_SPEECH_MS) || (heardAt >= 0 && now - heardAt >= LONGEST_MS)
            || (quietAt >= 0 && now - quietAt >= AFTER_SPEECH_MS)) {
          capturing = false;
          session.end();
          finishBy = SystemClock.elapsedRealtime() + FINISH_MS;
        }
        for (HostRecognizers.Event e; (e = session.next(0)).kind != HostRecognizers.NOTHING; ) {
          if (e.kind == HostRecognizers.SOUND_START && heardAt < 0) heardAt = now;
          // Speech again after a pause: still the same sentence.
          quietAt = e.kind == HostRecognizers.SOUND_END ? now : e.kind == HostRecognizers.SOUND_START ? -1 : quietAt;
          int answer = handle(e, heardAt >= 0);
          if (answer >= 0) return answer;
        }
      } else {
        HostRecognizers.Event e = session.next(CHUNK_MS);
        if (e.kind == HostRecognizers.SOUND_START) heardAt = 0;
        int answer = handle(e, heardAt >= 0);
        if (answer >= 0) return answer;
        if (SystemClock.elapsedRealtime() >= finishBy) {
          Log.w(TAG, "le moteur de reconnaissance ne répond plus");
          return SpeechRecognizer.ERROR_SERVER;
        }
      }
    }
    return 0;
  }

  /** What {@link #dictate} returns, or -1 when the sentence goes on. */
  private int handle(HostRecognizers.Event event, boolean heard) {
    switch (event.kind) {
      case HostRecognizers.SOUND_START:
        tell(this::beginning);
        return -1;
      case HostRecognizers.SOUND_END:
        tell(this::ending);
        return -1;
      case HostRecognizers.HYPOTHESIS: {
        Bundle bundle = new Bundle();
        bundle.putStringArrayList(SpeechRecognizer.RESULTS_RECOGNITION, new ArrayList<>(Collections.singletonList(event.texts[0])));
        tell(() -> {
          beginning();
          if (partials && !ended) callback.partialResults(bundle);
        });
        return -1;
      }
      case HostRecognizers.RESULT: {
        Bundle bundle = new Bundle();
        bundle.putStringArrayList(SpeechRecognizer.RESULTS_RECOGNITION, new ArrayList<>(Arrays.asList(event.texts)));
        bundle.putFloatArray(SpeechRecognizer.CONFIDENCE_SCORES, event.confidences);
        tell(() -> {
          beginning();
          ending();
          over = true;
          callback.results(bundle);
        });
        return 0;
      }
      case HostRecognizers.NO_MATCH:
        return SpeechRecognizer.ERROR_NO_MATCH;
      case HostRecognizers.STREAM_END:
        return heard ? SpeechRecognizer.ERROR_NO_MATCH : SpeechRecognizer.ERROR_SPEECH_TIMEOUT;
      case HostRecognizers.FAILED:
        Log.w(TAG, "échec du moteur de reconnaissance : " + event.why);
        return SpeechRecognizer.ERROR_SERVER;
      default:
        return -1;
    }
  }

  static float level(short[] samples, int count) {
    double sum = 0;
    for (int i = 0; i < count; i++) sum += (double) samples[i] * samples[i];
    double db = 10 * Math.log10(Math.max(sum / count, 1) / (32768.0 * 32768.0));
    double part = Math.min(Math.max((db - LEAST_DB) / (MOST_DB - LEAST_DB), 0), 1);
    return (float) (LEAST_RMS + part * (MOST_RMS - LEAST_RMS));
  }

  // --- On the main thread ----------------------------------------------------------------------------------

  private void tell(Call call) {
    main.post(() -> {
      if (cancelled || over) return;
      try {
        call.run();
      } catch (RemoteException e) {
        over = true;  // nobody listens anymore
        cancel();
      }
    });
  }

  private void fail(int error) {
    tell(() -> {
      if (begun) ending();
      over = true;
      callback.error(error);
    });
  }

  private void beginning() throws RemoteException {
    if (begun) return;
    begun = true;
    callback.beginningOfSpeech();
  }

  private void ending() throws RemoteException {
    if (ended) return;
    ended = true;
    callback.endOfSpeech();
  }
}
