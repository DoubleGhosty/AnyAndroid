package android.speech;

// Declaration of the framework class for javac only (see runtime/android-host/README.md).
public interface RecognitionListener {
  void onReadyForSpeech(android.os.Bundle params);

  void onBeginningOfSpeech();

  void onRmsChanged(float rmsdB);

  void onBufferReceived(byte[] buffer);

  void onEndOfSpeech();

  void onError(int error);

  void onResults(android.os.Bundle results);

  void onPartialResults(android.os.Bundle partialResults);

  void onEvent(int eventType, android.os.Bundle params);
}
