package aa.host.services;

import android.os.IThermalService;
import android.os.IThermalStatusListener;

/**
 * The "thermalservice" service, which PowerManager needs to be created. AnyAndroid reads no
 * temperature: the status is always THERMAL_STATUS_NONE. A status listener is told it once when
 * it registers, as ThermalManagerService.postStatusListener does; it never changes after. The
 * other methods are not implemented and answer neutral values (no throttling), as the trace of
 * the services shows.
 */
public final class ThermalService extends IThermalService.Stub {
  /** Temperature.THROTTLING_NONE. */
  private static final int THERMAL_STATUS_NONE = 0;

  private final java.util.List<IThermalStatusListener> statusListeners = new java.util.ArrayList<>();

  public ThermalService() {}

  public boolean registerThermalStatusListener(IThermalStatusListener listener) {
    synchronized (statusListeners) {
      for (IThermalStatusListener l : statusListeners) {
        if (l.asBinder() == listener.asBinder()) return false;
      }
      statusListeners.add(listener);
    }
    try {
      listener.onStatusChange(THERMAL_STATUS_NONE);
    } catch (android.os.RemoteException e) {
      // As postStatusListener: a dead listener is only logged.
    }
    return true;
  }

  public boolean unregisterThermalStatusListener(IThermalStatusListener listener) {
    synchronized (statusListeners) {
      return statusListeners.removeIf(l -> l.asBinder() == listener.asBinder());
    }
  }

  public int getCurrentThermalStatus() {
    return THERMAL_STATUS_NONE;
  }
}
