package android.speech.tts;

import android.content.Context;
import android.os.Bundle;
import java.io.File;
import java.util.List;
import java.util.Locale;
import java.util.Set;

public class TextToSpeech {
  public static final int SUCCESS = Stubs.integer();
  public static final int ERROR = Stubs.integer();
  public static final int ERROR_SYNTHESIS = Stubs.integer();
  public static final int ERROR_INVALID_REQUEST = Stubs.integer();
  public static final int LANG_COUNTRY_AVAILABLE = Stubs.integer();
  public static final int LANG_AVAILABLE = Stubs.integer();
  public static final int LANG_NOT_SUPPORTED = Stubs.integer();
  public static final int QUEUE_FLUSH = Stubs.integer();
  public static final int QUEUE_ADD = Stubs.integer();

  public interface OnInitListener {
    void onInit(int status);
  }

  public class Engine {
    public static final int CHECK_VOICE_DATA_PASS = Stubs.integer();
    public static final int CHECK_VOICE_DATA_FAIL = Stubs.integer();
    public static final String ACTION_CHECK_TTS_DATA = Stubs.string();
    public static final String INTENT_ACTION_TTS_SERVICE = Stubs.string();
    public static final String EXTRA_AVAILABLE_VOICES = Stubs.string();
    public static final String EXTRA_UNAVAILABLE_VOICES = Stubs.string();
    public static final String EXTRA_CHECK_VOICE_DATA_FOR = Stubs.string();
    public static final String KEY_FEATURE_EMBEDDED_SYNTHESIS = Stubs.string();
  }

  public static class EngineInfo {
    public String name;
    public String label;
  }

  public TextToSpeech(Context context, OnInitListener listener) {}

  public TextToSpeech(Context context, OnInitListener listener, String engine) {}

  public void shutdown() {}

  public int speak(CharSequence text, int queueMode, Bundle params, String utteranceId) {
    throw new RuntimeException("stub");
  }

  public int synthesizeToFile(CharSequence text, Bundle params, File file, String utteranceId) {
    throw new RuntimeException("stub");
  }

  public int playSilentUtterance(long durationInMs, int queueMode, String utteranceId) {
    throw new RuntimeException("stub");
  }

  public boolean isSpeaking() {
    throw new RuntimeException("stub");
  }

  public int stop() {
    throw new RuntimeException("stub");
  }

  public int setSpeechRate(float speechRate) {
    throw new RuntimeException("stub");
  }

  public int setPitch(float pitch) {
    throw new RuntimeException("stub");
  }

  public int setLanguage(Locale loc) {
    throw new RuntimeException("stub");
  }

  public int isLanguageAvailable(Locale loc) {
    throw new RuntimeException("stub");
  }

  public Set<Locale> getAvailableLanguages() {
    throw new RuntimeException("stub");
  }

  public Set<Voice> getVoices() {
    throw new RuntimeException("stub");
  }

  public int setVoice(Voice voice) {
    throw new RuntimeException("stub");
  }

  public Voice getVoice() {
    throw new RuntimeException("stub");
  }

  public Voice getDefaultVoice() {
    throw new RuntimeException("stub");
  }

  public int setOnUtteranceProgressListener(UtteranceProgressListener listener) {
    throw new RuntimeException("stub");
  }

  public String getDefaultEngine() {
    throw new RuntimeException("stub");
  }

  public List<EngineInfo> getEngines() {
    throw new RuntimeException("stub");
  }
}
