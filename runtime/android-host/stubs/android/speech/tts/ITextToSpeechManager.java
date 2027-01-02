package android.speech.tts;

import android.os.Binder;
import android.os.IBinder;
import android.os.IInterface;

public interface ITextToSpeechManager extends IInterface {
  void createSession(String engine, ITextToSpeechSessionCallback managerCallback);

  abstract class Stub extends Binder implements ITextToSpeechManager {
    @Override
    public IBinder asBinder() {
      throw new RuntimeException("stub");
    }
  }
}
