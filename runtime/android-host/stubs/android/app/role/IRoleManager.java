package android.app.role;

import android.os.Binder;
import android.os.IBinder;
import android.os.IInterface;

// Only the methods AnyAndroid implements (the others answer neutral values).
public interface IRoleManager extends IInterface {
  abstract class Stub extends Binder implements IRoleManager {
    public Stub() {}

    @Override
    public IBinder asBinder() {
      return this;
    }
  }
}
