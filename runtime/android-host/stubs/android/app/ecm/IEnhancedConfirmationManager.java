package android.app.ecm;

import android.os.Binder;
import android.os.IBinder;
import android.os.IInterface;

// Only the methods AnyAndroid implements (the others answer neutral values).
public interface IEnhancedConfirmationManager extends IInterface {
  abstract class Stub extends Binder implements IEnhancedConfirmationManager {
    public Stub() {}

    @Override
    public IBinder asBinder() {
      return this;
    }
  }
}
