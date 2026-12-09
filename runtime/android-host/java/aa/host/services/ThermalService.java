package aa.host.services;

import android.os.IThermalService;

/**
 * The "thermalservice" service, which PowerManager needs to be created. AnyAndroid reads no
 * temperature: its methods are not implemented and answer neutral values (no status listener,
 * no throttling), as the trace of the services shows.
 */
public final class ThermalService extends IThermalService.Stub {
  public ThermalService() {}
}
