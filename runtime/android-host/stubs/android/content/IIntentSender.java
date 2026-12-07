package android.content;

import android.os.Binder;
import android.os.IBinder;
import android.os.IInterface;

public interface IIntentSender extends IInterface {
  abstract class Stub extends Binder implements IIntentSender {
    public Stub() {}

    @Override
    public IBinder asBinder() {
      throw new RuntimeException("stub");
    }
  }
}
