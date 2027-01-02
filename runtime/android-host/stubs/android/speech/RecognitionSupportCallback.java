package android.speech;

// Declaration of the framework class for javac only (see runtime/android-host/README.md).
public interface RecognitionSupportCallback {
  void onSupportResult(RecognitionSupport recognitionSupport);

  void onError(int error);
}
