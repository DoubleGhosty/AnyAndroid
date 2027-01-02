package android.hardware.biometrics;

public class BiometricPrompt {
  public static class Builder {
    public Builder(android.content.Context context) {}

    public Builder setTitle(CharSequence title) {
      throw new RuntimeException("stub");
    }

    public Builder setSubtitle(CharSequence subtitle) {
      throw new RuntimeException("stub");
    }

    public Builder setDescription(CharSequence description) {
      throw new RuntimeException("stub");
    }

    public Builder setAllowedAuthenticators(int authenticators) {
      throw new RuntimeException("stub");
    }

    public Builder setNegativeButton(CharSequence text, java.util.concurrent.Executor executor,
        android.content.DialogInterface.OnClickListener listener) {
      throw new RuntimeException("stub");
    }

    public BiometricPrompt build() {
      throw new RuntimeException("stub");
    }
  }

  public static final class CryptoObject {
    public CryptoObject(javax.crypto.Cipher cipher) {}

    public javax.crypto.Cipher getCipher() {
      throw new RuntimeException("stub");
    }
  }

  public static class AuthenticationResult {
    AuthenticationResult() {}

    public CryptoObject getCryptoObject() {
      throw new RuntimeException("stub");
    }

    public int getAuthenticationType() {
      throw new RuntimeException("stub");
    }
  }

  public abstract static class AuthenticationCallback {
    public AuthenticationCallback() {}

    public void onAuthenticationError(int errorCode, CharSequence errString) {}

    public void onAuthenticationSucceeded(AuthenticationResult result) {}

    public void onAuthenticationFailed() {}
  }

  BiometricPrompt() {}

  public void authenticate(android.os.CancellationSignal cancel, java.util.concurrent.Executor executor,
      AuthenticationCallback callback) {}

  public void authenticate(CryptoObject crypto, android.os.CancellationSignal cancel, java.util.concurrent.Executor executor,
      AuthenticationCallback callback) {}
}
