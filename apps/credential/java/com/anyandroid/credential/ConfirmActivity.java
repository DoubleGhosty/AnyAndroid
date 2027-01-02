package com.anyandroid.credential;

import android.app.Activity;
import android.hardware.biometrics.BiometricPrompt;
import android.os.Bundle;
import android.os.CancellationSignal;
import android.util.Log;

/**
 * KeyguardManager.ACTION_CONFIRM_DEVICE_CREDENTIAL: the person is asked by BiometricPrompt, for their credential alone. The
 * answer is RESULT_OK once they were recognized, and RESULT_CANCELED, which an activity answers by itself, in every other case.
 */
public final class ConfirmActivity extends Activity {
  private static final String TAG = "ConfirmActivity";
  /** KeyguardManager.EXTRA_TITLE and EXTRA_DESCRIPTION. */
  private static final String EXTRA_TITLE = "android.app.extra.TITLE", EXTRA_DESCRIPTION = "android.app.extra.DESCRIPTION";
  /** BiometricManager.Authenticators.DEVICE_CREDENTIAL. */
  private static final int DEVICE_CREDENTIAL = 0x8000;

  private final CancellationSignal cancel = new CancellationSignal();

  @Override
  protected void onCreate(Bundle state) {
    super.onCreate(state);
    CharSequence title = getIntent().getCharSequenceExtra(EXTRA_TITLE);
    if (title == null || title.length() == 0) title = getString(getResources().getIdentifier("title", "string", getPackageName()));
    BiometricPrompt.Builder prompt = new BiometricPrompt.Builder(this).setTitle(title).setAllowedAuthenticators(DEVICE_CREDENTIAL);
    CharSequence description = getIntent().getCharSequenceExtra(EXTRA_DESCRIPTION);
    if (description != null) prompt.setDescription(description);
    String caller = callerLabel();
    if (caller != null) prompt.setSubtitle(caller);
    prompt.build().authenticate(cancel, getMainExecutor(), new BiometricPrompt.AuthenticationCallback() {
      @Override
      public void onAuthenticationSucceeded(BiometricPrompt.AuthenticationResult result) {
        setResult(RESULT_OK, null);
        finish();
      }

      @Override
      public void onAuthenticationError(int code, CharSequence text) {
        Log.w(TAG, "Not confirmed: error " + code);
        finish();
      }
    });
  }

  /** Who asks, for the prompt to say so; null when nobody waits for an answer. */
  private String callerLabel() {
    String caller = getCallingPackage();
    if (caller == null) return null;
    try {
      return getPackageManager().getApplicationLabel(getPackageManager().getApplicationInfo(caller, 0)).toString();
    } catch (android.content.pm.PackageManager.NameNotFoundException e) {
      return caller;
    }
  }

  @Override
  protected void onDestroy() {
    cancel.cancel();
    super.onDestroy();
  }
}
