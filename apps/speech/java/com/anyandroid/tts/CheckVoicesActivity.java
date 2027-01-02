package com.anyandroid.tts;

import android.app.Activity;
import android.content.Intent;
import android.os.Bundle;
import android.speech.tts.TextToSpeech.Engine;
import java.util.ArrayList;

/**
 * ACTION_CHECK_TTS_DATA, without a screen: the voices there are ("fra-FRA"…), of the languages asked for
 * (EXTRA_CHECK_VOICE_DATA_FOR) if any. None is "unavailable", which means one the user could install from here.
 */
public final class CheckVoicesActivity extends Activity {
  @Override
  protected void onCreate(Bundle savedInstanceState) {
    super.onCreate(savedInstanceState);
    ArrayList<String> asked = getIntent().getStringArrayListExtra(Engine.EXTRA_CHECK_VOICE_DATA_FOR);
    ArrayList<String> available = VoiceCatalog.read().availableVoices(asked);
    Intent data = new Intent();
    data.putStringArrayListExtra(Engine.EXTRA_AVAILABLE_VOICES, available);
    data.putStringArrayListExtra(Engine.EXTRA_UNAVAILABLE_VOICES, new ArrayList<>());
    setResult(available.isEmpty() ? Engine.CHECK_VOICE_DATA_FAIL : Engine.CHECK_VOICE_DATA_PASS, data);
    finish();
  }
}
