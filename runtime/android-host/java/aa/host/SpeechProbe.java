package aa.host;

import android.app.Activity;
import android.content.Context;
import android.content.Intent;
import android.content.pm.ApplicationInfo;
import android.os.IBinder;
import android.os.ServiceManager;
import android.os.SystemClock;
import android.speech.tts.ITextToSpeechManager;
import android.speech.tts.ITextToSpeechSession;
import android.speech.tts.ITextToSpeechSessionCallback;
import android.speech.tts.TextToSpeech;
import android.speech.tts.UtteranceProgressListener;
import android.speech.tts.Voice;
import java.io.File;
import java.nio.ByteBuffer;
import java.nio.ByteOrder;
import java.nio.file.Files;
import java.util.ArrayList;
import java.util.List;
import java.util.Locale;
import java.util.TreeSet;

/**
 * TextToSpeech in an application (e2e process-speech*): the engine, its languages and its voices, what the listener of an
 * utterance is told, the two queues, a stop, a file, and the platform's own way to the engine. The same on a device without
 * voices, and in an application that does not say it looks for engines: then there is none.
 */
public final class SpeechProbe {
  private static final String ENGINE = "com.anyandroid.tts";
  private static final long LONGEST_MS = 60_000;

  private static Activity activity;
  private static String checked;

  private SpeechProbe() {}

  public static Object run(Object app) {
    new Thread(() -> {
      try {
        check((Context) app);
      } catch (Throwable t) {
        say("échec " + t);
        t.printStackTrace();
      }
      ProcessLauncher.endFromProbe();
    }, "sonde").start();
    return Boolean.FALSE;
  }

  /** From samples/speech-demo. */
  public static synchronized void created(Activity a) {
    activity = a;
  }

  public static synchronized void checked(int result, Intent data) {
    checked = (result == TextToSpeech.Engine.CHECK_VOICE_DATA_PASS ? "oui" : "non") + ", "
        + (data == null ? null : data.getStringArrayListExtra(TextToSpeech.Engine.EXTRA_AVAILABLE_VOICES));
    SpeechProbe.class.notifyAll();
  }

  private static void say(String line) {
    System.out.println("parole : " + line);
  }

  /** What an utterance's listener is told. */
  private static final class Listener extends UtteranceProgressListener {
    final List<String> events = new ArrayList<>();
    int ended;

    private synchronized void add(String event, boolean end) {
      events.add(event);
      if (end) ended++;
      notifyAll();
    }

    @Override
    public void onStart(String id) {
      add(id + " commence", false);
    }

    @Override
    public void onRangeStart(String id, int start, int end, int frame) {
      add(id + " [" + start + ", " + end + "[ à " + frame, false);
    }

    @Override
    public void onDone(String id) {
      add(id + " fini", true);
    }

    @Override
    public void onStop(String id, boolean interrupted) {
      add(id + (interrupted ? " interrompu" : " retiré"), true);
    }

    @Override
    public void onError(String id) {
      add(id + " erreur", true);
    }

    @Override
    public void onError(String id, int code) {
      add(id + " erreur " + code, true);
    }

    /** All since the last time, once `count` utterances have ended. */
    synchronized String take(int count) throws InterruptedException {
      long end = SystemClock.uptimeMillis() + LONGEST_MS;
      for (long left; ended < count && (left = end - SystemClock.uptimeMillis()) > 0; ) wait(left);
      String all = String.join(", ", events);
      events.clear();
      ended = 0;
      return all;
    }

    synchronized void await(String event) throws InterruptedException {
      long end = SystemClock.uptimeMillis() + LONGEST_MS;
      for (long left; !events.contains(event) && (left = end - SystemClock.uptimeMillis()) > 0; ) wait(left);
    }
  }

  /** The answer of onInit. */
  private static final class Ready implements TextToSpeech.OnInitListener {
    private Integer status;

    @Override
    public synchronized void onInit(int s) {
      status = s;
      notifyAll();
    }

    synchronized String await() throws InterruptedException {
      long end = SystemClock.uptimeMillis() + LONGEST_MS;
      for (long left; status == null && (left = end - SystemClock.uptimeMillis()) > 0; ) wait(left);
      return status == null ? "rien" : status == TextToSpeech.SUCCESS ? "SUCCESS" : "ERROR";
    }
  }

  private static void check(Context app) throws Exception {
    package_(app);
    Ready ready = new Ready();
    TextToSpeech tts = new TextToSpeech(app, ready);
    String status = ready.await();
    say("onInit : " + status);
    List<String> engines = new ArrayList<>();
    for (TextToSpeech.EngineInfo e : tts.getEngines()) engines.add(e.name + " « " + e.label + " »");
    say("moteurs : " + engines + ", par défaut " + tts.getDefaultEngine());
    checkData();
    if (status.equals("SUCCESS")) {
      voices(tts);
      speak(app, tts);
    }
    tts.shutdown();
    platform(app);
  }

  private static void package_(Context app) {
    Object pm = Reflect.call(app, "getPackageManager");
    try {
      ApplicationInfo ai = (ApplicationInfo) Reflect.call(pm, "getApplicationInfo", ENGINE, 0);
      say("paquet : système " + ((ai.flags & 1) != 0) + ", uid " + ai.uid + ", noms " + List.of((Object[]) Reflect.call(pm, "getPackagesForUid", ai.uid)));
    } catch (RuntimeException e) {
      say("paquet : inconnu");
    }
    List<?> services = (List<?>) Reflect.call(pm, "queryIntentServices", new Intent(TextToSpeech.Engine.INTENT_ACTION_TTS_SERVICE), 0);
    List<?> named = (List<?>) Reflect.call(pm, "queryIntentServices",
        new Intent(TextToSpeech.Engine.INTENT_ACTION_TTS_SERVICE).setPackage(ENGINE), 0);
    say("services : " + services.size() + ", dans son paquet " + named.size());
  }

  /** ACTION_CHECK_TTS_DATA, asked by the activity. */
  private static void checkData() throws InterruptedException {
    Activity a;
    synchronized (SpeechProbe.class) {
      a = activity;
    }
    if (a == null) return;
    try {
      a.startActivityForResult(new Intent(TextToSpeech.Engine.ACTION_CHECK_TTS_DATA), 1);
    } catch (RuntimeException e) {
      say("données : " + e.getClass().getSimpleName());
      return;
    }
    synchronized (SpeechProbe.class) {
      long end = SystemClock.uptimeMillis() + LONGEST_MS;
      for (long left; checked == null && (left = end - SystemClock.uptimeMillis()) > 0; ) SpeechProbe.class.wait(left);
      say("données : " + checked);
    }
  }

  private static void voices(TextToSpeech tts) {
    TreeSet<String> languages = new TreeSet<>(), voices = new TreeSet<>();
    for (Locale l : tts.getAvailableLanguages()) languages.add(l.toLanguageTag());
    for (Voice v : tts.getVoices()) voices.add(v.getName() + " (" + v.getLocale().toLanguageTag() + (v.isNetworkConnectionRequired() ? ", réseau)" : ")"));
    say("langues : " + languages);
    say("voix : " + voices);
    say("disponibles : fr-FR " + tts.isLanguageAvailable(Locale.FRANCE) + ", fr-CA " + tts.isLanguageAvailable(Locale.CANADA_FRENCH)
        + ", en " + tts.isLanguageAvailable(Locale.ENGLISH) + ", de " + tts.isLanguageAvailable(Locale.GERMANY));
    say("allemand : " + tts.setLanguage(Locale.GERMANY));
    say("français : " + tts.setLanguage(Locale.FRANCE) + ", voix " + tts.getVoice().getName());
  }

  private static void speak(Context app, TextToSpeech tts) throws Exception {
    Listener listener = new Listener();
    tts.setOnUtteranceProgressListener(listener);
    int add = TextToSpeech.QUEUE_ADD, flush = TextToSpeech.QUEUE_FLUSH;

    tts.speak("Il était une fois", flush, null, "a");
    say("lire : " + listener.take(1));

    tts.speak("un", add, null, "a");
    tts.speak("deux", add, null, "b");
    say("à la suite : " + listener.take(2));

    String longer = "ceci est une phrase que personne ne laissera finir car une autre arrive à sa place";
    tts.speak(longer, add, null, "a");
    tts.speak("jamais dit", add, null, "b");
    listener.await("a commence");
    tts.speak("un", flush, null, "c");
    say("à la place : " + words(listener.take(3)));

    tts.speak(longer, add, null, "a");
    tts.speak("jamais dit", add, null, "b");
    listener.await("a commence");
    say("parle : " + tts.isSpeaking());
    tts.stop();
    say("arrêt : " + words(listener.take(2)) + ", parle " + tts.isSpeaking());

    file(app, tts, listener);

    // The second voice takes longer than the test to say anything (AA_HOST_VOICES): only a stop that reaches it ends it.
    for (Voice v : tts.getVoices()) if (v.getLocale().equals(Locale.US)) tts.setVoice(v);
    say("autre voix : " + tts.getVoice().getName());
    tts.speak("never", add, null, "a");
    Thread.sleep(500);
    tts.stop();
    say("arrêt avant le son : " + listener.take(1));
    tts.setLanguage(Locale.FRANCE);
    tts.speak("un", add, null, "b");
    say("puis : " + listener.take(1));
  }

  /**
   * Without the words of "a", which the moment of the stop decides, and with the ends of "a" and "b" in order: two threads of
   * the engine tell them. Those of "c" come after, as they came.
   */
  private static String words(String events) {
    List<String> before = new ArrayList<>(), after = new ArrayList<>();
    for (String e : events.split(", (?=[abc] )")) {
      if (e.startsWith("c ") || !after.isEmpty()) after.add(e);
      else if (!e.startsWith("a [")) before.add(e);
    }
    before.sort(null);
    before.addAll(after);
    return String.join(", ", before);
  }

  /** FileSynthesisCallback.rangeStart (android-17.0.0_r1) gives the listener the frame first: start, end and frame are mixed. */
  private static void file(Context app, TextToSpeech tts, Listener listener) throws Exception {
    File out = new File((File) Reflect.call(app, "getCacheDir"), "parole.wav");
    for (float[] s : new float[][] {{1, 1}, {2, 1}, {1, 2}}) {
      tts.setSpeechRate(s[0]);
      tts.setPitch(s[1]);
      tts.synthesizeToFile("Il était une fois", null, out, "f");
      String events = listener.take(1);
      ByteBuffer b = ByteBuffer.wrap(Files.readAllBytes(out.toPath())).order(ByteOrder.LITTLE_ENDIAN);
      int rate = b.getInt(24), bytes = b.getInt(40), waves = 0;
      for (int i = 46; i < b.capacity(); i += 2) if (b.getShort(i - 2) < 0 && b.getShort(i) >= 0) waves++;
      byte[] riff = new byte[4];
      b.get(riff);
      say("fichier, débit " + s[0] + ", hauteur " + s[1] + " : " + new String(riff, "US-ASCII") + ", format " + b.getShort(20) + ", "
          + b.getShort(22) + " voie, " + rate + " Hz, " + b.getShort(34) + " bits, " + bytes * 1000L / (rate * 2) + " ms, entier "
          + (bytes == b.capacity() - 44) + ", " + waves + " ondes");
      say("  " + events);
      out.delete();
    }
    tts.setSpeechRate(1);
    tts.setPitch(1);
  }

  /** The "texttospeech" service, which the platform's own TextToSpeech uses. */
  private static void platform(Context app) throws Exception {
    ITextToSpeechManager manager = (ITextToSpeechManager) Reflect.callStatic(Reflect.type("android.speech.tts.ITextToSpeechManager$Stub"),
        "asInterface", ServiceManager.getService("texttospeech"));
    for (String engine : new String[] {ENGINE, null}) {
      List<String> events = new ArrayList<>();
      ITextToSpeechSession[] session = new ITextToSpeechSession[1];
      manager.createSession(engine, new ITextToSpeechSessionCallback.Stub() {
        private void add(String event) {
          synchronized (events) {
            events.add(event);
            events.notifyAll();
          }
        }

        @Override
        public void onConnected(ITextToSpeechSession s, IBinder service) {
          session[0] = s;
          add("liée " + service.isBinderAlive());
        }

        @Override
        public void onDisconnected() {
          add("déliée");
        }

        @Override
        public void onError(String error) {
          add("erreur « " + error + " »");
        }
      });
      await(events, 1);
      if (session[0] != null) {
        session[0].disconnect();
        await(events, 2);
      }
      synchronized (events) {
        say("session de la plateforme, moteur " + engine + " : " + events);
      }
    }
  }

  private static void await(List<String> events, int count) throws InterruptedException {
    synchronized (events) {
      long end = SystemClock.uptimeMillis() + LONGEST_MS;
      for (long left; events.size() < count && (left = end - SystemClock.uptimeMillis()) > 0; ) events.wait(left);
    }
  }
}
