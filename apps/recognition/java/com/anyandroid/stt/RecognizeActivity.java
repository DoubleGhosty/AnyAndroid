package com.anyandroid.stt;

import android.R;
import android.app.Activity;
import android.app.AlertDialog;
import android.app.PendingIntent;
import android.content.ComponentName;
import android.content.Context;
import android.content.DialogInterface;
import android.content.Intent;
import android.os.Bundle;
import android.speech.RecognitionListener;
import android.speech.RecognizerIntent;
import android.speech.SpeechRecognizer;
import android.util.Log;
import android.view.View;
import android.view.ViewGroup;
import android.widget.LinearLayout;
import android.widget.ProgressBar;
import android.widget.TextView;
import java.util.ArrayList;

/**
 * ACTION_RECOGNIZE_SPEECH: listens for an application that does not do it itself, by the same service as the others. It shows
 * the text as it is heard and the level of the sound, then gives the results back. After an error, one can try again; to leave
 * then gives that error back (RecognizerIntent.RESULT_*).
 */
public final class RecognizeActivity extends Activity implements RecognitionListener {
  private static final String TAG = "RecognizeActivity";
  /** What the service understands, of what it was asked. */
  private static final String[] TEXTS = {RecognizerIntent.EXTRA_LANGUAGE, RecognizerIntent.EXTRA_LANGUAGE_MODEL};

  private SpeechRecognizer recognizer;
  private AlertDialog dialog;
  private TextView text;
  private ProgressBar level;
  /** Of the last attempt. */
  private int result = RESULT_CANCELED;

  @Override
  protected void onCreate(Bundle state) {
    super.onCreate(state);
    AlertDialog.Builder builder = new AlertDialog.Builder(this, R.style.Theme_DeviceDefault_Light_Dialog_Alert);
    Context themed = builder.getContext();
    text = new TextView(themed);
    text.setTextSize(20);
    level = new ProgressBar(themed, null, R.attr.progressBarStyleHorizontal);
    level.setMax(100);
    LinearLayout views = new LinearLayout(themed);
    views.setOrientation(LinearLayout.VERTICAL);
    int space = Math.round(24 * getResources().getDisplayMetrics().density);
    views.setPadding(space, space / 2, space, 0);
    int match = ViewGroup.LayoutParams.MATCH_PARENT, wrap = ViewGroup.LayoutParams.WRAP_CONTENT;
    views.addView(text, new LinearLayout.LayoutParams(match, wrap, 0));
    views.addView(level, new LinearLayout.LayoutParams(match, wrap, 0));

    String prompt = getIntent().getStringExtra(RecognizerIntent.EXTRA_PROMPT);
    dialog = builder.setTitle(prompt != null && !prompt.isEmpty() ? prompt : string("app_name"))
        .setView(views)
        .setNegativeButton(R.string.cancel, (d, which) -> leave())
        .setPositiveButton(string("retry"), null)
        .setOnCancelListener(d -> leave())
        .create();
    dialog.setCanceledOnTouchOutside(false);
    dialog.show();
    // Not the listener of the dialog, which would close it.
    dialog.getButton(DialogInterface.BUTTON_POSITIVE).setOnClickListener(v -> listen());

    recognizer = SpeechRecognizer.createSpeechRecognizer(this, new ComponentName(this, RecognizerService.class));
    recognizer.setRecognitionListener(this);
    listen();
  }

  private String string(String name) {
    return getString(getResources().getIdentifier(name, "string", getPackageName()));
  }

  private void listen() {
    result = RESULT_CANCELED;
    show("wait", false);
    Intent asked = getIntent();
    Intent intent = new Intent(RecognizerIntent.ACTION_RECOGNIZE_SPEECH).putExtra(RecognizerIntent.EXTRA_PARTIAL_RESULTS, true);
    for (String name : TEXTS) if (asked.getStringExtra(name) != null) intent.putExtra(name, asked.getStringExtra(name));
    int most = asked.getIntExtra(RecognizerIntent.EXTRA_MAX_RESULTS, 0);
    if (most > 0) intent.putExtra(RecognizerIntent.EXTRA_MAX_RESULTS, most);
    recognizer.startListening(intent);
  }

  private void show(String name, boolean retry) {
    text.setText(string(name));
    level.setProgress(0);
    level.setVisibility(retry ? View.INVISIBLE : View.VISIBLE);
    dialog.getButton(DialogInterface.BUTTON_POSITIVE).setVisibility(retry ? View.VISIBLE : View.GONE);
  }

  private void leave() {
    setResult(result, null);
    finish();
  }

  /** Nobody is listened to behind another screen. */
  @Override
  protected void onStop() {
    super.onStop();
    if (!isFinishing()) leave();
  }

  @Override
  protected void onDestroy() {
    recognizer.destroy();
    dialog.dismiss();
    super.onDestroy();
  }

  // --- RecognitionListener -----------------------------------------------------------------------------------

  @Override
  public void onReadyForSpeech(Bundle params) {
    show("speak", false);
  }

  @Override
  public void onRmsChanged(float rms) {
    level.setProgress(Math.round((rms + 2) * 100 / 12));  // from -2 to 10
  }

  @Override
  public void onPartialResults(Bundle partial) {
    ArrayList<String> texts = partial.getStringArrayList(SpeechRecognizer.RESULTS_RECOGNITION);
    if (texts != null && !texts.isEmpty()) text.setText(texts.get(0));
  }

  @Override
  public void onEndOfSpeech() {
    level.setProgress(0);
  }

  @Override
  public void onResults(Bundle results) {
    Intent data = new Intent()
        .putStringArrayListExtra(RecognizerIntent.EXTRA_RESULTS, results.getStringArrayList(SpeechRecognizer.RESULTS_RECOGNITION))
        .putExtra(RecognizerIntent.EXTRA_CONFIDENCE_SCORES, results.getFloatArray(SpeechRecognizer.CONFIDENCE_SCORES));
    PendingIntent target = getIntent().getParcelableExtra(RecognizerIntent.EXTRA_RESULTS_PENDINGINTENT, PendingIntent.class);
    if (target != null) {
      Bundle more = getIntent().getBundleExtra(RecognizerIntent.EXTRA_RESULTS_PENDINGINTENT_BUNDLE);
      try {
        target.send(this, RESULT_OK, more != null ? new Intent(data).putExtras(more) : data);
      } catch (PendingIntent.CanceledException e) {
        Log.w(TAG, "EXTRA_RESULTS_PENDINGINTENT : " + e);
      }
    }
    setResult(RESULT_OK, data);
    finish();
  }

  @Override
  public void onError(int error) {
    switch (error) {
      case 6:  // ERROR_SPEECH_TIMEOUT
        failed("error_silence", RecognizerIntent.RESULT_NO_MATCH);
        break;
      case 7:  // ERROR_NO_MATCH
        failed("error_nothing", RecognizerIntent.RESULT_NO_MATCH);
        break;
      case 3:  // ERROR_AUDIO
        failed("error_audio", RecognizerIntent.RESULT_AUDIO_ERROR);
        break;
      case 8:  // ERROR_RECOGNIZER_BUSY
        failed("error_busy", RecognizerIntent.RESULT_CLIENT_ERROR);
        break;
      case 12:  // ERROR_LANGUAGE_NOT_SUPPORTED
      case 13:  // ERROR_LANGUAGE_UNAVAILABLE
        failed("error_language", RecognizerIntent.RESULT_CLIENT_ERROR);
        break;
      default:
        failed("error_other", RecognizerIntent.RESULT_SERVER_ERROR);
    }
  }

  private void failed(String message, int code) {
    result = code;
    show(message, true);
  }

  @Override
  public void onBeginningOfSpeech() {}

  @Override
  public void onBufferReceived(byte[] buffer) {}

  @Override
  public void onEvent(int type, Bundle params) {}
}
