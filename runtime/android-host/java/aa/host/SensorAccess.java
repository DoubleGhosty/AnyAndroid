package aa.host;

import android.os.Binder;
import android.os.IBinder;
import android.os.Parcel;
import android.os.RemoteException;
import android.os.ServiceManager;

/**
 * What a process may read of the sensors of the device (runtime/framework-bridge/host_sensors.h), as
 * aa.host.services.SensorService says. The process samples them itself; on a phone, libsensor speaks to a native service
 * of the same name.
 */
public final class SensorAccess {
  public static final String SERVICE = "sensorservice";
  /** WATCH: package, callback; the answer: flags, then an order and whether the process may read. */
  public static final int WATCH = 1;
  /** CHANGED, to the callback: an order and whether the process may read. */
  public static final int CHANGED = 1;
  /** The flags: 200 Hz at most without the permission, and told so. */
  public static final int CAPPED = 1, DEBUGGABLE = 2;

  private static final class Callback extends Binder {
    @Override
    protected boolean onTransact(int code, Parcel data, Parcel reply, int flags) throws RemoteException {
      if (code != CHANGED) return super.onTransact(code, data, reply, flags);
      active(data.readInt(), data.readInt() != 0);
      return true;
    }
  }

  private static final Callback CALLBACK = new Callback();
  private static int last = -1;

  private SensorAccess() {}

  /** Sensor.TYPE_* of the sensors of the device. */
  public static int[] types() {
    return nativeTypes();
  }

  /** An answer and a change may cross: the last one said counts. */
  private static synchronized void active(int order, boolean active) {
    if (order < last) return;
    last = order;
    nativeActive(active);
  }

  /** The flags of the package; called by sensor_limits, once for each. */
  private static int open(String packageName) throws RemoteException {
    IBinder service = ServiceManager.getService(SERVICE);
    if (service == null) return 0;  // no system server: the host's own programs
    Parcel data = Parcel.obtain();
    Parcel reply = Parcel.obtain();
    try {
      data.writeString(packageName);
      data.writeStrongBinder(CALLBACK);
      service.transact(WATCH, data, reply, 0);
      reply.readException();
      int flags = reply.readInt();
      active(reply.readInt(), reply.readInt() != 0);
      return flags;
    } finally {
      data.recycle();
      reply.recycle();
    }
  }

  private static native int[] nativeTypes();

  private static native void nativeActive(boolean active);
}
