package aa.host;

import android.content.Context;
import android.os.SystemClock;
import android.speech.tts.TextToSpeech;
import android.speech.tts.UtteranceProgressListener;
import android.speech.tts.Voice;
import java.io.File;
import java.nio.ByteBuffer;
import java.nio.ByteOrder;
import java.nio.file.Files;
import java.util.ArrayList;
import java.util.Comparator;
import java.util.List;

/**
 * The real voices of the PC, by hand (tools/dev/try-voices.sh), never in a test: each says its name into a file, and nothing is
 * played.
 */
public final class VoicesProbe {
  private static final long LONGEST_MS = 60_000;

  private VoicesProbe() {}

  public static Object run(Object app) {
    new Thread(() -> {
      try {
        check((Context) app);
      } catch (Throwable t) {
        t.printStackTrace();
      }
      ProcessLauncher.endFromProbe();
    }, "sonde").start();
    return Boolean.FALSE;
  }

  private static void say(String line) {
    System.out.println("voix : " + line);
  }

  /** What a file does not show: the rate, and a text that is given up. */
  private static void direct(HostVoices.Voice voice) throws InterruptedException {
    String text = "un deux trois quatre cinq six sept huit neuf dix. ";
    for (double rate : new double[] {1, 2}) {
      HostVoices.Speech s = HostVoices.synthesize(1, text, voice.id, rate, 1.5);
      say("débit " + rate + " : état " + s.status + ", " + (s.wav == null ? s.why : s.wav.length + " octets"));
    }
    HostVoices.Speech[] given = new HostVoices.Speech[1];
    Thread t = new Thread(() -> given[0] = HostVoices.synthesize(2, text.repeat(400), voice.id, 1, 1));
    t.start();
    Thread.sleep(100);
    long start = SystemClock.uptimeMillis();
    HostVoices.cancel(2);
    t.join();
    say("long texte abandonné : état " + given[0].status + " après " + (SystemClock.uptimeMillis() - start) + " ms");
  }

  private static void check(Context app) throws Exception {
    long start = SystemClock.uptimeMillis();
    HostVoices.Voice[] own = HostVoices.list();
    say(own.length + " voix de Windows, lues en " + (SystemClock.uptimeMillis() - start) + " ms");
    Object lock = new Object();
    int[] status = {1};  // neither SUCCESS nor ERROR
    String[] last = new String[1];
    int[] ranges = new int[1];
    TextToSpeech tts = new TextToSpeech(app, s -> {
      synchronized (lock) {
        status[0] = s;
        lock.notifyAll();
      }
    });
    synchronized (lock) {
      long end = SystemClock.uptimeMillis() + LONGEST_MS;
      for (long left; status[0] == 1 && (left = end - SystemClock.uptimeMillis()) > 0; ) lock.wait(left);
    }
    if (own.length > 0) direct(own[0]);
    say("onInit : " + status[0] + ", moteur " + tts.getDefaultEngine());
    if (status[0] != TextToSpeech.SUCCESS) return;
    tts.setOnUtteranceProgressListener(new UtteranceProgressListener() {
      private void end(String event) {
        synchronized (lock) {
          last[0] = event;
          lock.notifyAll();
        }
      }

      @Override
      public void onStart(String id) {}

      @Override
      public void onRangeStart(String id, int first, int end, int frame) {
        synchronized (lock) {
          ranges[0]++;
        }
      }

      @Override
      public void onDone(String id) {
        end("fini");
      }

      @Override
      public void onError(String id) {
        end("erreur");
      }

      @Override
      public void onError(String id, int code) {
        end("erreur " + code);
      }
    });
    List<Voice> voices = new ArrayList<>(tts.getVoices());
    voices.sort(Comparator.comparing(Voice::getName));
    for (Voice v : voices) {
      tts.setVoice(v);
      File out = new File((File) Reflect.call(app, "getCacheDir"), "voix-" + v.getName() + ".wav");
      boolean french = v.getLocale().getLanguage().equals("fr");
      String text = french ? "Bonjour, je lis ce texte à voix haute." : "Hello, I am reading this text aloud.";
      start = SystemClock.uptimeMillis();
      tts.synthesizeToFile(text, null, out, "f");
      String end;
      int words;
      synchronized (lock) {
        long limit = start + LONGEST_MS;
        for (long left; last[0] == null && (left = limit - SystemClock.uptimeMillis()) > 0; ) lock.wait(left);
        end = last[0];
        words = ranges[0];
        last[0] = null;
        ranges[0] = 0;
      }
      long took = SystemClock.uptimeMillis() - start;
      ByteBuffer b = ByteBuffer.wrap(Files.readAllBytes(out.toPath())).order(ByteOrder.LITTLE_ENDIAN);
      int peak = 0;
      for (int i = 44; i + 2 <= b.capacity(); i += 2) peak = Math.max(peak, Math.abs(b.getShort(i)));
      say(v.getName() + " (" + v.getLocale().toLanguageTag() + ") : " + end + " en " + took + " ms, " + words + " mots, "
          + b.getInt(24) + " Hz, " + b.getShort(22) + " voie, " + b.getInt(40) * 1000L / b.getInt(28) + " ms de son, crête " + peak);
    }
    tts.shutdown();
  }
}
