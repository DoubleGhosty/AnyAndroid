package aa.host.services;

/**
 * The "batteryproperties" service (healthd's IBatteryPropertiesRegistrar, BatteryMonitor::
 * getProperty): the capacity (level) and status of the battery, from the host's power supply
 * as ACTION_BATTERY_CHANGED reports it (SystemBroadcasts); the quantities no gauge here measures
 * (charge counter, currents, energy, dates, health) are NAME_NOT_FOUND, which BatteryManager
 * reports as Integer.MIN_VALUE / Long.MIN_VALUE. A PC without battery has no capacity either.
 */
public final class BatteryPropertiesService extends android.os.IBatteryPropertiesRegistrar.Stub {
  private static final int OK = 0, NAME_NOT_FOUND = -2;
  private static final int CAPACITY = 4, STATUS = 6;

  public int getProperty(int id, android.os.BatteryProperty prop) {
    switch (id) {
      case CAPACITY:
        if (!SystemBroadcasts.sPresent) return NAME_NOT_FOUND;
        prop.setLong(SystemBroadcasts.sLevel);
        return OK;
      case STATUS:
        prop.setLong(SystemBroadcasts.sStatus);
        return OK;
      default:
        return NAME_NOT_FOUND;
    }
  }

  public void scheduleUpdate() {}
}
