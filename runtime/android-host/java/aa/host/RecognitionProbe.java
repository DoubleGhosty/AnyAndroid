package aa.host;

import android.app.Activity;
import android.content.Context;
import android.content.Intent;
import android.content.pm.ApplicationInfo;
import android.os.Bundle;
import android.os.Handler;
import android.os.Looper;
import android.os.ParcelFileDescriptor;
import android.os.SystemClock;
import android.speech.RecognitionListener;
import android.speech.RecognitionSupport;
import android.speech.RecognitionSupportCallback;
import android.speech.RecognizerIntent;
import android.speech.SpeechRecognizer;
import java.io.File;
import java.io.FileOutputStream;
import java.io.OutputStream;
import java.util.ArrayList;
import java.util.Arrays;
import java.util.List;
import java.util.concurrent.Callable;
import java.util.concurrent.CompletableFuture;
import java.util.concurrent.TimeUnit;

/**
 * SpeechRecognizer in an application (e2e process-recognition*): the recognizer and its languages, what a listener is told of a
 * dictation, a stop, a cancellation, two at once, each error, a sound that the application gives, then the activity of
 * ACTION_RECOGNIZE_SPEECH. The same on a device without recognizers, and in an application that does not say it looks for them.
 */
public final class RecognitionProbe {
  private static final String PACKAGE = "com.anyandroid.stt";
  private static final String SAMPLE = "com.anyandroid.samples.recognition";
  private static final long LONGEST_MS = 60_000;
  private static final String[] ERRORS = {"0", "NETWORK_TIMEOUT", "NETWORK", "AUDIO", "SERVER", "CLIENT", "SPEECH_TIMEOUT",
      "NO_MATCH", "RECOGNIZER_BUSY", "INSUFFICIENT_PERMISSIONS", "TOO_MANY_REQUESTS", "SERVER_DISCONNECTED",
      "LANGUAGE_NOT_SUPPORTED", "LANGUAGE_UNAVAILABLE", "CANNOT_CHECK_SUPPORT", "CANNOT_LISTEN_TO_DOWNLOAD_EVENTS"};

  private static final CompletableFuture<Activity> activity = new CompletableFuture<>();
  private static CompletableFuture<String> answer;

  private RecognitionProbe() {}

  private interface Check {
    void run(Context app) throws Exception;
  }

  public static Object run(Object app) {
    return start((Context) app, RecognitionProbe::check, true);
  }

  private static Object start(Context app, Check check, boolean end) {
    new Thread(() -> {
      try {
        check.run(app);
      } catch (Throwable t) {
        say("échec " + t);
        t.printStackTrace();
      }
      if (end) ProcessLauncher.endFromProbe();
    }, "sonde").start();
    return Boolean.FALSE;
  }

  /** From samples/recognition-demo. */
  public static void created(Activity a) {
    activity.complete(a);
  }

  public static synchronized void answered(int result, Intent data) {
    ArrayList<String> texts = data == null ? null : data.getStringArrayListExtra(RecognizerIntent.EXTRA_RESULTS);
    answer.complete("code " + result + ", " + texts + (texts == null ? "" : " "
        + Arrays.toString((float[]) Reflect.call(data, "getFloatArrayExtra", RecognizerIntent.EXTRA_CONFIDENCE_SCORES))));
  }

  private static void say(String line) {
    System.out.println("dictée : " + line);
  }

  /** What a listener is told, in order; the level, told ten times a second, once as long as it does not change. */
  static final class Listener implements RecognitionListener {
    private final List<String> events = new ArrayList<>();
    private boolean ended;

    private synchronized void add(String event, boolean end) {
      if (events.isEmpty() || !events.get(events.size() - 1).equals(event)) events.add(event);
      ended |= end;
      notifyAll();
    }

    private static String of(Bundle b) {
      float[] c = b.getFloatArray(SpeechRecognizer.CONFIDENCE_SCORES);
      return b.getStringArrayList(SpeechRecognizer.RESULTS_RECOGNITION) + (c == null ? "" : " " + Arrays.toString(c));
    }

    @Override
    public void onReadyForSpeech(Bundle params) {
      add("prêt", false);
    }

    @Override
    public void onBeginningOfSpeech() {
      add("début", false);
    }

    @Override
    public void onRmsChanged(float rms) {
      add("niveau " + rms, false);
    }

    @Override
    public void onBufferReceived(byte[] buffer) {
      add("son", false);
    }

    @Override
    public void onEndOfSpeech() {
      add("fin", false);
    }

    @Override
    public void onError(int error) {
      add("erreur " + ERRORS[error], true);
    }

    @Override
    public void onResults(Bundle results) {
      add("résultats " + of(results), true);
    }

    @Override
    public void onPartialResults(Bundle partial) {
      add("partiel " + of(partial), false);
    }

    @Override
    public void onEvent(int type, Bundle params) {
      add("événement " + type, false);
    }

    /** All since the last time, once the dictation has ended, or the time is over. The levels apart: a thread tells them. */
    synchronized String take(long longest) throws InterruptedException {
      long end = SystemClock.uptimeMillis() + longest;
      for (long left; !ended && (left = end - SystemClock.uptimeMillis()) > 0; ) wait(left);
      List<String> levels = new ArrayList<>(), others = new ArrayList<>();
      for (String e : events) {
        List<String> to = e.startsWith("niveau ") ? levels : others;
        if (to == others || !levels.contains(e)) to.add(e);
      }
      events.clear();
      ended = false;
      others.addAll(levels);
      return String.join(", ", others);
    }

    synchronized void await(String event) throws InterruptedException {
      long end = SystemClock.uptimeMillis() + LONGEST_MS;
      for (long left; !events.contains(event) && (left = end - SystemClock.uptimeMillis()) > 0; ) wait(left);
    }
  }

  /** SpeechRecognizer is only for the main thread. */
  private static <T> T onMain(Callable<T> what) throws Exception {
    CompletableFuture<T> done = new CompletableFuture<>();
    new Handler(Looper.getMainLooper()).post(() -> {
      try {
        done.complete(what.call());
      } catch (Throwable t) {
        done.completeExceptionally(t);
      }
    });
    return done.get(LONGEST_MS, TimeUnit.MILLISECONDS);
  }

  private static final class Ear {
    final Listener listener = new Listener();
    final SpeechRecognizer recognizer;

    Ear(Context app) throws Exception {
      recognizer = onMain(() -> {
        SpeechRecognizer r = SpeechRecognizer.createSpeechRecognizer(app);
        r.setRecognitionListener(listener);
        return r;
      });
    }

    void start(Intent intent) throws Exception {
      onMain(() -> {
        recognizer.startListening(intent);
        return null;
      });
    }

    void stop() throws Exception {
      onMain(() -> {
        recognizer.stopListening();
        return null;
      });
    }

    void cancel() throws Exception {
      onMain(() -> {
        recognizer.cancel();
        return null;
      });
    }

    void destroy() throws Exception {
      onMain(() -> {
        recognizer.destroy();
        return null;
      });
    }

    String dictate(Intent intent) throws Exception {
      start(intent);
      return listener.take(LONGEST_MS);
    }
  }

  private static Intent in(String language) {
    return new Intent(RecognizerIntent.ACTION_RECOGNIZE_SPEECH).putExtra(RecognizerIntent.EXTRA_LANGUAGE, language);
  }

  private static void check(Context app) throws Exception {
    boolean available = package_(app);
    Ear ear = new Ear(app);
    support(ear);
    if (!available) {
      say("sans reconnaissance : " + ear.dictate(in("fr-FR")));
    } else {
      say("sans la permission : " + ear.dictate(in("fr-FR")));
      say("sans la permission, son donné : " + ear.dictate(given(app, in("fr-FR"), 16_000, 1, 300, 8_000)));
      ProcessLauncher.permissionFromProbe(SAMPLE, "android.permission.RECORD_AUDIO", true);
      dictations(app, ear);
      errors(app, ear);
    }
    ear.destroy();
    screen();
  }

  private static boolean package_(Context app) throws Exception {
    Object pm = Reflect.call(app, "getPackageManager");
    try {
      ApplicationInfo ai = (ApplicationInfo) Reflect.call(pm, "getApplicationInfo", PACKAGE, 0);
      say("paquet : système " + ((ai.flags & 1) != 0) + ", uid " + ai.uid);
    } catch (RuntimeException e) {
      say("paquet : inconnu");
    }
    boolean available = SpeechRecognizer.isRecognitionAvailable(app);
    say("disponible : " + available + ", sur l'appareil seulement : " + SpeechRecognizer.isOnDeviceRecognitionAvailable(app));
    say("réglage : " + Reflect.callStatic(Reflect.type("android.provider.Settings$Secure"), "getString",
        Reflect.call(app, "getContentResolver"), "voice_recognition_service"));
    return available;
  }

  private static void support(Ear ear) throws Exception {
    CompletableFuture<String> told = new CompletableFuture<>();
    onMain(() -> {
      ear.recognizer.checkRecognitionSupport(in("fr-FR"), Runnable::run, new RecognitionSupportCallback() {
        @Override
        public void onSupportResult(RecognitionSupport s) {
          told.complete("sur l'appareil " + s.getInstalledOnDeviceLanguages() + ", en ligne " + s.getOnlineLanguages());
        }

        @Override
        public void onError(int error) {
          told.complete("erreur " + ERRORS[error]);
        }
      });
      return null;
    });
    String all;
    try {
      all = told.get(5, TimeUnit.SECONDS);
    } catch (java.util.concurrent.TimeoutException e) {
      all = "rien";
    }
    say("langues : " + all);
  }

  private static int recordings(Context app) {
    return ((List<?>) Reflect.call(Reflect.call(app, "getSystemService", "audio"), "getActiveRecordingConfigurations")).size();
  }

  private static void dictations(Context app, Ear ear) throws Exception {
    Intent partials = in("fr-FR").putExtra(RecognizerIntent.EXTRA_PARTIAL_RESULTS, true);
    say("avec des résultats partiels : " + ear.dictate(partials));
    say("un seul résultat : " + ear.dictate(in("fr").putExtra(RecognizerIntent.EXTRA_MAX_RESULTS, 1)));

    ear.start(partials);
    ear.listener.await("début");
    say("enregistrements pendant la dictée : " + recordings(app));
    ear.stop();
    String stopped = ear.listener.take(LONGEST_MS);
    say("arrêtée : " + stopped.substring(stopped.indexOf("fin")));

    ear.start(partials);
    ear.listener.await("début");
    ear.cancel();
    ear.listener.take(300);
    say("annulée : « " + ear.listener.take(1_000) + " », enregistrements " + recordings(app));

    Ear second = new Ear(app);
    ear.start(in("fr-FR"));
    ear.listener.await("début");
    say("une deuxième en même temps : " + second.dictate(in("fr-FR")));
    say("la première : " + ear.listener.take(LONGEST_MS));
    say("puis la deuxième : " + second.dictate(in("fr-FR")));
    second.destroy();
  }

  private static void errors(Context app, Ear ear) throws Exception {
    say("langue absente : " + ear.dictate(in("ja-JP")));
    say("autre région : " + ear.dictate(in("fr-CA")));
    say("langue en panne : " + ear.dictate(in("de-DE")));
    say("rien de compris : " + ear.dictate(in("en-US")));
    say("son donné, 8 kHz : " + ear.dictate(given(app, in("fr-FR"), 8_000, 1, 1_500, 8_000)));
    say("son donné, silence : " + ear.dictate(given(app, in("fr-FR"), 16_000, 1, 1_000, 0)));
    say("son donné, stéréo : " + ear.dictate(given(app, in("fr-FR"), 16_000, 2, 1_000, 8_000)));
  }

  /** With a file of `ms` milliseconds, always at that level. */
  private static Intent given(Context app, Intent intent, int rate, int channels, int ms, int level) throws Exception {
    File file = new File((File) Reflect.call(app, "getCacheDir"), "dictee.pcm");
    byte[] bytes = new byte[rate * ms / 1000 * channels * 2];
    for (int i = 0; i < bytes.length; i++) bytes[i] = (byte) (i % 2 == 0 ? level : level >> 8);
    try (OutputStream out = new FileOutputStream(file)) {
      out.write(bytes);
    }
    Reflect.call(intent, "putExtra", RecognizerIntent.EXTRA_AUDIO_SOURCE, ParcelFileDescriptor.open(file, 0x10000000));  // read only
    return intent.putExtra(RecognizerIntent.EXTRA_AUDIO_SOURCE_CHANNEL_COUNT, channels)
        .putExtra(RecognizerIntent.EXTRA_AUDIO_SOURCE_SAMPLING_RATE, rate);
  }

  /** ACTION_RECOGNIZE_SPEECH, asked by the activity. */
  private static void screen() throws Exception {
    Activity a;
    try {
      a = activity.get(5, TimeUnit.SECONDS);
    } catch (java.util.concurrent.TimeoutException e) {
      return;  // not samples/recognition-demo
    }
    say("écran : " + ask(a, in("fr-FR").putExtra(RecognizerIntent.EXTRA_MAX_RESULTS, 2)));
  }

  private static String ask(Activity a, Intent intent) throws Exception {
    answer = new CompletableFuture<>();
    try {
      a.startActivityForResult(intent, 1);
    } catch (RuntimeException e) {
      return e.getClass().getSimpleName();
    }
    return answer.get(LONGEST_MS, TimeUnit.MILLISECONDS);
  }

  /** The microphone hears nothing: the time after which the recognizer gives up. */
  public static final class Silence {
    private Silence() {}

    public static Object run(Object app) {
      return start((Context) app, context -> {
        ProcessLauncher.permissionFromProbe(SAMPLE, "android.permission.RECORD_AUDIO", true);
        Ear ear = new Ear(context);
        long start = SystemClock.uptimeMillis();
        String told = ear.dictate(in("fr-FR"));
        long time = SystemClock.uptimeMillis() - start;
        say("silence : " + told + ", après cinq secondes " + (time >= 5_000));
        ear.destroy();
      }, true);
    }
  }

  /** The screen of ACTION_RECOGNIZE_SPEECH, on a sentence that is not understood: until it is cancelled, then again. */
  public static final class Screen {
    private Screen() {}

    public static Object run(Object app) {
      return start((Context) app, context -> {
        Activity a = activity.get(LONGEST_MS, TimeUnit.MILLISECONDS);
        say("écran : " + ask(a, in("en-US").putExtra(RecognizerIntent.EXTRA_PROMPT, "Que cherchez-vous ?")));
        ask(a, in("en-US"));
      }, false);
    }
  }
}
