package android.media.session;

import android.os.Binder;
import android.os.IBinder;
import android.os.IInterface;

public interface ISession extends IInterface {
  abstract class Stub extends Binder implements ISession {
    public Stub() {}

    @Override
    public IBinder asBinder() {
      throw new RuntimeException("stub");
    }
  }
}
