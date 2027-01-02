package android.speech;

import android.content.ComponentName;
import android.content.Context;
import android.content.Intent;

// Declaration of the framework class for javac only (see runtime/android-host/README.md).
public class SpeechRecognizer {
  public static final String CONFIDENCE_SCORES = Stubs.string();
  public static final String RESULTS_RECOGNITION = Stubs.string();
  public static final int ERROR_AUDIO = Stubs.integer();
  public static final int ERROR_SERVER = Stubs.integer();
  public static final int ERROR_CLIENT = Stubs.integer();
  public static final int ERROR_SPEECH_TIMEOUT = Stubs.integer();
  public static final int ERROR_NO_MATCH = Stubs.integer();
  public static final int ERROR_RECOGNIZER_BUSY = Stubs.integer();
  public static final int ERROR_TOO_MANY_REQUESTS = Stubs.integer();
  public static final int ERROR_SERVER_DISCONNECTED = Stubs.integer();
  public static final int ERROR_LANGUAGE_NOT_SUPPORTED = Stubs.integer();
  public static final int ERROR_LANGUAGE_UNAVAILABLE = Stubs.integer();

  // Package-private in the framework.
  SpeechRecognizer() {}

  public static boolean isRecognitionAvailable(Context context) {
    throw new RuntimeException("stub");
  }

  public static boolean isOnDeviceRecognitionAvailable(Context context) {
    throw new RuntimeException("stub");
  }

  public static SpeechRecognizer createSpeechRecognizer(Context context) {
    throw new RuntimeException("stub");
  }

  public static SpeechRecognizer createSpeechRecognizer(Context context, ComponentName serviceComponent) {
    throw new RuntimeException("stub");
  }

  public void setRecognitionListener(RecognitionListener listener) {
    throw new RuntimeException("stub");
  }

  public void startListening(Intent recognizerIntent) {
    throw new RuntimeException("stub");
  }

  public void stopListening() {
    throw new RuntimeException("stub");
  }

  public void cancel() {
    throw new RuntimeException("stub");
  }

  public void destroy() {
    throw new RuntimeException("stub");
  }

  public void checkRecognitionSupport(Intent recognizerIntent, java.util.concurrent.Executor executor,
      RecognitionSupportCallback supportListener) {
    throw new RuntimeException("stub");
  }
}
