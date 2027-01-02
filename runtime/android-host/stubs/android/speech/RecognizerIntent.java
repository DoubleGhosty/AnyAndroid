package android.speech;

// Declaration of the framework class for javac only (see runtime/android-host/README.md).
public class RecognizerIntent {
  public static final String ACTION_RECOGNIZE_SPEECH = Stubs.string();
  public static final String EXTRA_AUDIO_SOURCE = Stubs.string();
  public static final String EXTRA_AUDIO_SOURCE_CHANNEL_COUNT = Stubs.string();
  public static final String EXTRA_AUDIO_SOURCE_ENCODING = Stubs.string();
  public static final String EXTRA_AUDIO_SOURCE_SAMPLING_RATE = Stubs.string();
  public static final String EXTRA_CONFIDENCE_SCORES = Stubs.string();
  public static final String EXTRA_LANGUAGE = Stubs.string();
  public static final String EXTRA_LANGUAGE_MODEL = Stubs.string();
  public static final String EXTRA_MAX_RESULTS = Stubs.string();
  public static final String EXTRA_PARTIAL_RESULTS = Stubs.string();
  public static final String EXTRA_PROMPT = Stubs.string();
  public static final String EXTRA_RESULTS = Stubs.string();
  public static final String EXTRA_RESULTS_PENDINGINTENT = Stubs.string();
  public static final String EXTRA_RESULTS_PENDINGINTENT_BUNDLE = Stubs.string();
  public static final int RESULT_NO_MATCH = Stubs.integer();
  public static final int RESULT_CLIENT_ERROR = Stubs.integer();
  public static final int RESULT_SERVER_ERROR = Stubs.integer();
  public static final int RESULT_AUDIO_ERROR = Stubs.integer();
}
