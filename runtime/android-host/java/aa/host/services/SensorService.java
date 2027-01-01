package aa.host.services;

import aa.host.SensorAccess;
import android.content.pm.ApplicationInfo;
import android.os.Binder;
import android.os.IBinder;
import android.os.Parcel;
import android.os.RemoteException;
import java.util.Arrays;
import java.util.HashMap;
import java.util.Map;

/**
 * What SensorService (frameworks/native/services/sensorservice, android-17.0.0_r1) knows of its clients: how fast an
 * application may read the motion sensors (isRateCappedBasedOnPermission) and whether it is active (UidPolicy). The events
 * are made in the process of each client (host_sensors.h), which asks here through aa.host.SensorAccess.
 *
 * <p>An application is active as long as it has an activity in front or a foreground service. Android waits about a minute
 * before it calls a uid idle; here the events stop at once.
 *
 * <p>Not done: the switch of the sensors' privacy, that of the microphone (which caps the motion sensors too).
 */
public final class SensorService extends Binder {
  private static final String HIGH_SAMPLING_RATE = "android.permission.HIGH_SAMPLING_RATE_SENSORS";
  private static final int S = 31;

  private static final class Client {
    int uid;
    IBinder callback;
    boolean active;
  }

  private final PackageService packages;
  /** By their callback, one for each process. */
  private final Map<IBinder, Client> clients = new HashMap<>();
  private int order;

  public SensorService(PackageService packages) {
    this.packages = packages;
    ForegroundUids.listenImportance(this::update);
  }

  @Override
  protected boolean onTransact(int code, Parcel data, Parcel reply, int flags) throws RemoteException {
    if (code != SensorAccess.WATCH) return super.onTransact(code, data, reply, flags);
    int uid = Binder.getCallingUid();
    String packageName = data.readString();
    IBinder callback = data.readStrongBinder();
    int said = limits(packageName, uid);
    final int now;
    final boolean active;
    synchronized (this) {
      Client c = clients.get(callback);
      if (c == null) {
        c = new Client();
        c.uid = uid;
        c.callback = callback;
        clients.put(callback, c);
        callback.linkToDeath(() -> gone(callback), 0);
      }
      active = c.active = ForegroundUids.important(uid);
      now = ++order;
    }
    reply.writeNoException();
    reply.writeInt(said);
    reply.writeInt(now);
    reply.writeInt(active ? 1 : 0);
    return true;
  }

  private synchronized void gone(IBinder callback) {
    clients.remove(callback);
  }

  /** The flags of SensorAccess; those of the first package of the uid when the name is another's. */
  private int limits(String packageName, int uid) {
    String[] own = packages.getPackagesForUid(uid);
    if (own == null || own.length == 0) return 0;  // the system itself
    String name = Arrays.asList(own).contains(packageName) ? packageName : own[0];
    if (packages.getTargetSdkVersion(name) < S || packages.checkUidPermission(HIGH_SAMPLING_RATE, uid) == 0) return 0;
    ApplicationInfo info = packages.getApplicationInfo(name, 0, uid / 100000);
    boolean debuggable = info != null && (info.flags & 2 /* FLAG_DEBUGGABLE */) != 0;
    return SensorAccess.CAPPED | (debuggable ? SensorAccess.DEBUGGABLE : 0);
  }

  /** On the background thread. */
  private void update() {
    synchronized (this) {
      for (Client c : clients.values()) {
        boolean active = ForegroundUids.important(c.uid);
        if (active == c.active) continue;
        c.active = active;
        Parcel data = Parcel.obtain();
        try {
          data.writeInt(++order);
          data.writeInt(active ? 1 : 0);
          c.callback.transact(SensorAccess.CHANGED, data, null, 1 /* FLAG_ONEWAY */);
        } catch (RemoteException e) {
          // Dead: its death is told apart.
        } finally {
          data.recycle();
        }
      }
    }
  }
}
