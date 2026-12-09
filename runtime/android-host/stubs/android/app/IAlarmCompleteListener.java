package android.app;

import android.os.Binder;
import android.os.IBinder;
import android.os.IInterface;

public interface IAlarmCompleteListener extends IInterface {
  abstract class Stub extends Binder implements IAlarmCompleteListener {
    public Stub() {}

    @Override
    public IBinder asBinder() {
      throw new RuntimeException("stub");
    }
  }

  void alarmComplete(IBinder who);
}
