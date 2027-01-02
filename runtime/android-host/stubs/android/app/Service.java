package android.app;

import android.content.ContextWrapper;

public abstract class Service extends ContextWrapper {
  public Service() {}

  public abstract android.os.IBinder onBind(android.content.Intent intent);

  public int onStartCommand(android.content.Intent intent, int flags, int startId) {
    return 0;
  }

  public void onDestroy() {}
}
