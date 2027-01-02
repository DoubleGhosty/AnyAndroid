package android.speech.tts;

import android.app.Service;
import java.util.List;
import java.util.Set;

public abstract class TextToSpeechService extends Service {
  @Override
  public android.os.IBinder onBind(android.content.Intent intent) {
    throw new RuntimeException("stub");
  }

  public TextToSpeechService() {}

  protected abstract int onIsLanguageAvailable(String lang, String country, String variant);

  protected abstract String[] onGetLanguage();

  protected abstract int onLoadLanguage(String lang, String country, String variant);

  protected abstract void onStop();

  protected abstract void onSynthesizeText(SynthesisRequest request, SynthesisCallback callback);

  protected Set<String> onGetFeaturesForLanguage(String lang, String country, String variant) {
    throw new RuntimeException("stub");
  }

  public List<Voice> onGetVoices() {
    throw new RuntimeException("stub");
  }

  public String onGetDefaultVoiceNameFor(String lang, String country, String variant) {
    throw new RuntimeException("stub");
  }

  public int onLoadVoice(String voiceName) {
    throw new RuntimeException("stub");
  }

  public int onIsValidVoiceName(String voiceName) {
    throw new RuntimeException("stub");
  }
}
