package android.media.session;

import android.os.Binder;
import android.os.IBinder;
import android.os.IInterface;

public interface ISessionController extends IInterface {
  abstract class Stub extends Binder implements ISessionController {
    public Stub() {}

    @Override
    public IBinder asBinder() {
      throw new RuntimeException("stub");
    }
  }
}
