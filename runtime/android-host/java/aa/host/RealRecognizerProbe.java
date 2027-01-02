package aa.host;

import android.content.Context;
import android.content.Intent;
import android.os.Handler;
import android.os.Looper;
import android.os.ParcelFileDescriptor;
import android.os.SystemClock;
import android.speech.RecognizerIntent;
import android.speech.SpeechRecognizer;
import android.speech.tts.TextToSpeech;
import android.speech.tts.UtteranceProgressListener;
import java.io.File;
import java.nio.ByteBuffer;
import java.nio.ByteOrder;
import java.nio.file.Files;
import java.util.Arrays;
import java.util.Locale;
import java.util.concurrent.CompletableFuture;
import java.util.concurrent.TimeUnit;

/**
 * By hand (tools/dev/try-recognition.sh): a French voice of the PC writes each sentence into a file, and the French recognizer
 * of the PC is given that file (EXTRA_AUDIO_SOURCE). No microphone and no loudspeaker.
 */
public final class RealRecognizerProbe {
  private static final long LONGEST_MS = 60_000;
  private static final String[] SENTENCES = {
      "Bonjour tout le monde.", "Il fait beau aujourd'hui à Paris.", "Le train part demain matin à huit heures.",
      "Je voudrais réserver une table pour quatre personnes.", "La reconnaissance vocale fonctionne sur cet ordinateur."};

  private RealRecognizerProbe() {}

  public static Object run(Object app) {
    new Thread(() -> {
      try {
        check((Context) app);
      } catch (Throwable t) {
        System.out.println("essai : échec " + t);
        t.printStackTrace();
      }
      ProcessLauncher.endFromProbe();
    }, "sonde").start();
    return Boolean.FALSE;
  }

  private static void check(Context app) throws Exception {
    System.out.println("essai : reconnaissance disponible : " + SpeechRecognizer.isRecognitionAvailable(app));
    CompletableFuture<Integer> ready = new CompletableFuture<>();
    TextToSpeech tts = new TextToSpeech(app, ready::complete);
    if (ready.get(LONGEST_MS, TimeUnit.MILLISECONDS) != TextToSpeech.SUCCESS
        || tts.setLanguage(Locale.FRANCE) < TextToSpeech.LANG_AVAILABLE) {
      System.out.println("essai : aucune voix française");
      return;
    }
    ProcessLauncher.permissionFromProbe("com.anyandroid.samples.recognition", "android.permission.RECORD_AUDIO", true);
    System.out.println("essai : voix " + tts.getVoice().getName());
    for (int i = 0; i < SENTENCES.length; i++) {
      File wav = new File((File) Reflect.call(app, "getCacheDir"), "dictee-" + (i + 1) + ".wav");
      CompletableFuture<Boolean> written = new CompletableFuture<>();
      tts.setOnUtteranceProgressListener(new UtteranceProgressListener() {
        @Override
        public void onStart(String id) {}

        @Override
        public void onDone(String id) {
          written.complete(true);
        }

        @Override
        public void onError(String id) {
          written.complete(false);
        }
      });
      tts.synthesizeToFile(SENTENCES[i], null, wav, "f" + i);
      if (!written.get(LONGEST_MS, TimeUnit.MILLISECONDS)) {
        System.out.println("essai : la voix a échoué");
        continue;
      }
      System.out.println("essai : dit      « " + SENTENCES[i] + " »");
      System.out.println("essai : compris  " + understood(app, wav));
    }
    tts.shutdown();
  }

  private static String understood(Context app, File wav) throws Exception {
    ByteBuffer b = ByteBuffer.wrap(Files.readAllBytes(wav.toPath())).order(ByteOrder.LITTLE_ENDIAN);
    int channels = b.getShort(22), rate = b.getInt(24);
    File pcm = new File(wav.getPath() + ".pcm");
    Files.write(pcm.toPath(), Arrays.copyOfRange(b.array(), 44, b.capacity()));  // FileSynthesisCallback's header
    Intent intent = new Intent(RecognizerIntent.ACTION_RECOGNIZE_SPEECH).putExtra(RecognizerIntent.EXTRA_LANGUAGE, "fr-FR")
        .putExtra(RecognizerIntent.EXTRA_PARTIAL_RESULTS, true).putExtra(RecognizerIntent.EXTRA_MAX_RESULTS, 3)
        .putExtra(RecognizerIntent.EXTRA_AUDIO_SOURCE_CHANNEL_COUNT, channels)
        .putExtra(RecognizerIntent.EXTRA_AUDIO_SOURCE_SAMPLING_RATE, rate);
    Reflect.call(intent, "putExtra", RecognizerIntent.EXTRA_AUDIO_SOURCE, ParcelFileDescriptor.open(pcm, 0x10000000));  // read only
    RecognitionProbe.Listener listener = new RecognitionProbe.Listener();
    SpeechRecognizer[] recognizer = new SpeechRecognizer[1];
    Handler main = new Handler(Looper.getMainLooper());
    long start = SystemClock.uptimeMillis();
    main.post(() -> {
      recognizer[0] = SpeechRecognizer.createSpeechRecognizer(app);
      recognizer[0].setRecognitionListener(listener);
      recognizer[0].startListening(intent);
    });
    String told = listener.take(LONGEST_MS);
    long time = SystemClock.uptimeMillis() - start;
    main.post(() -> recognizer[0].destroy());
    int levels = told.indexOf(", niveau");
    return (levels < 0 ? told : told.substring(0, levels)) + " (" + time + " ms pour " + (b.capacity() - 44) * 1000L / (2L * channels * rate) + " ms de son à " + rate + " Hz)";
  }
}
