package aa.host.services;

import android.os.IThermalHeadroomListener;
import android.os.IThermalService;
import android.os.IThermalStatusListener;

/**
 * The "thermalservice" service, which PowerManager needs to be created. AnyAndroid reads no
 * temperature: it answers as ThermalManagerService on a device without the thermal HAL. The status
 * is always THERMAL_STATUS_NONE; a status listener is told it once when it registers, as
 * postStatusListener does, and it never changes after. The headroom is unknown. The other methods
 * are not implemented and answer neutral values, as the trace of the services shows.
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

  public float getThermalHeadroom(int forecastSeconds) {
    return Float.NaN;
  }

  public float[] getThermalHeadroomThresholds() {
    throw new IllegalStateException("Thermal HAL connection is not initialized");
  }

  public boolean registerThermalHeadroomListener(IThermalHeadroomListener listener) {
    return false;
  }
}
