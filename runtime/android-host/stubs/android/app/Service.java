package android.app;

import android.content.ContextWrapper;

public abstract class Service extends ContextWrapper {
  public Service() {}

  public abstract android.os.IBinder onBind(android.content.Intent intent);

  public void onDestroy() {}
}
