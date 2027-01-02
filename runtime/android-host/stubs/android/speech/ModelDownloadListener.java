package android.speech;

// Declaration of the framework class for javac only (see runtime/android-host/README.md).
public interface ModelDownloadListener {
  void onSuccess();

  void onError(int error);
}
