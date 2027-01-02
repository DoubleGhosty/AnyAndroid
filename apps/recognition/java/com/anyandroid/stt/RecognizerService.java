package com.anyandroid.stt;

import aa.host.HostRecognizers;
import android.content.AttributionSource;
import android.content.Intent;
import android.os.Handler;
import android.os.Looper;
import android.speech.ModelDownloadListener;
import android.speech.RecognitionService;
import android.speech.RecognitionSupport;
import android.speech.SpeechRecognizer;

/**
 * The speech recognizer of the device: Android's RecognitionService, which takes one dictation at a time and checks the
 * permission of the application that asks, on the recognizers of the PC (HostRecognizers).
 */
public final class RecognizerService extends RecognitionService {
  private final Handler main = new Handler(Looper.getMainLooper());
  private Dictation current;

  /**
   * RecognitionService calls it before it checks the permission, and onCancel when it is missing: nothing is opened before the
   * next turn of the main thread. (A context that names the application, made here, would even replace that check.)
   */
  @Override
  protected void onStartListening(Intent intent, Callback callback) {
    Dictation dictation = new Dictation(this, main, intent, callback);
    current = dictation;
    main.post(dictation::begin);
  }

  @Override
  protected void onStopListening(Callback callback) {
    if (current != null && current.isOf(callback)) current.stop();
  }

  @Override
  protected void onCancel(Callback callback) {
    if (current != null && current.isOf(callback)) cancel();
  }

  @Override
  public void onDestroy() {
    cancel();
    super.onDestroy();
  }

  private void cancel() {
    if (current != null) current.cancel();
    current = null;
  }

  /** All are on the PC; nothing can be downloaded from here, Windows installs its own. */
  @Override
  public void onCheckRecognitionSupport(Intent intent, AttributionSource source, SupportCallback callback) {
    callback.onSupportResult(new RecognitionSupport.Builder()
        .setInstalledOnDeviceLanguages(Languages.tags(HostRecognizers.list())).build());
  }

  @Override
  public void onTriggerModelDownload(Intent intent, AttributionSource source, ModelDownloadListener listener) {
    if (Languages.match(HostRecognizers.list(), Dictation.language(intent)) != null) {
      listener.onSuccess();
    } else {
      listener.onError(SpeechRecognizer.ERROR_LANGUAGE_NOT_SUPPORTED);
    }
  }
}
