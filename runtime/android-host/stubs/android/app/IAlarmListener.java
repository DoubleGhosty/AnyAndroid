package android.app;

import android.os.IInterface;

public interface IAlarmListener extends IInterface {
  void doAlarm(IAlarmCompleteListener callback);
}
