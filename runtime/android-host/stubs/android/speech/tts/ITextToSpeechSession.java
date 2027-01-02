package android.speech.tts;

import android.os.Binder;
import android.os.IBinder;
import android.os.IInterface;

public interface ITextToSpeechSession extends IInterface {
  void disconnect();

  abstract class Stub extends Binder implements ITextToSpeechSession {
    @Override
    public IBinder asBinder() {
      throw new RuntimeException("stub");
    }
  }
}
