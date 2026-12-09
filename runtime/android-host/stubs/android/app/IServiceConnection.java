package android.app;

import android.content.ComponentName;
import android.os.IBinder;

public interface IServiceConnection extends android.os.IInterface {
  void connected(ComponentName name, IBinder service, IBinderSession session, boolean dead);

  abstract class Stub extends android.os.Binder implements IServiceConnection {
    public Stub() {}

    @Override
    public IBinder asBinder() {
      throw new RuntimeException("stub");
    }
  }
}
