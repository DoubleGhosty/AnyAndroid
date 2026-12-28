package aa.host.services;

import android.os.Handler;

/** The thread of system_server for work that can wait (com.android.internal.os.BackgroundThread). */
final class SystemBackground {
  private SystemBackground() {}

  static Handler handler() {
    return (Handler) aa.host.Reflect.callStatic(aa.host.Reflect.type("com.android.internal.os.BackgroundThread"),
        "getHandler");
  }
}
