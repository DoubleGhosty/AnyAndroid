package android.speech;

import android.content.AttributionSource;
import android.content.Intent;
import android.os.RemoteException;

// Declaration of the framework class for javac only (see runtime/android-host/README.md).
public abstract class RecognitionService extends android.app.Service {
  public RecognitionService() {}

  @Override
  public final android.os.IBinder onBind(Intent intent) {
    throw new RuntimeException("stub");
  }

  protected abstract void onStartListening(Intent recognizerIntent, Callback listener);

  protected abstract void onCancel(Callback listener);

  protected abstract void onStopListening(Callback listener);

  public void onCheckRecognitionSupport(Intent recognizerIntent, AttributionSource attributionSource,
      SupportCallback supportCallback) {}

  public void onTriggerModelDownload(Intent recognizerIntent, AttributionSource attributionSource,
      ModelDownloadListener listener) {}

  public class Callback {
    private Callback() {}

    public void beginningOfSpeech() throws RemoteException {
      throw new RuntimeException("stub");
    }

    public void endOfSpeech() throws RemoteException {
      throw new RuntimeException("stub");
    }

    public void error(int error) throws RemoteException {
      throw new RuntimeException("stub");
    }

    public void partialResults(android.os.Bundle partialResults) throws RemoteException {
      throw new RuntimeException("stub");
    }

    public void readyForSpeech(android.os.Bundle params) throws RemoteException {
      throw new RuntimeException("stub");
    }

    public void results(android.os.Bundle results) throws RemoteException {
      throw new RuntimeException("stub");
    }

    public void rmsChanged(float rmsdB) throws RemoteException {
      throw new RuntimeException("stub");
    }

    public AttributionSource getCallingAttributionSource() {
      throw new RuntimeException("stub");
    }
  }

  public static class SupportCallback {
    private SupportCallback() {}

    public void onSupportResult(RecognitionSupport recognitionSupport) {
      throw new RuntimeException("stub");
    }
  }
}
