package aa.host.services;

import com.android.internal.telephony.ICarrierConfigChangeListener;
import com.android.internal.telephony.ICarrierPrivilegesCallback;
import com.android.internal.telephony.IOnSubscriptionsChangedListener;
import com.android.internal.telephony.IPhoneStateListener;
import com.android.internal.telephony.ISatelliteStateChangeListener;
import java.util.ArrayList;
import java.util.List;

/**
 * The "telephony.registry" service (TelephonyRegistry) of a device without telephony
 * (FEATURE_TELEPHONY is not declared): system_server still starts it, and it keeps its
 * listeners, but no subscription, phone state, carrier configuration or privilege change is ever
 * reported (SubscriptionManagerService and the phone process do not run). Listeners are kept
 * until removed, as TelephonyRegistry's records are.
 */
public final class TelephonyRegistryService extends com.android.internal.telephony.ITelephonyRegistry.Stub {
  private final List<Object> listeners = new ArrayList<>();

  private synchronized void add(Object listener) {
    if (listener != null && !listeners.contains(listener)) listeners.add(listener);
  }

  private synchronized void remove(Object listener) {
    listeners.remove(listener);
  }

  /** addOnSubscriptionsChangedListener: not called back, no subscription change ever occurring. */
  public void addOnSubscriptionsChangedListener(String pkg, String featureId, IOnSubscriptionsChangedListener callback) {
    add(callback);
  }

  public void addOnOpportunisticSubscriptionsChangedListener(String pkg, String featureId,
      IOnSubscriptionsChangedListener callback) {
    add(callback);
  }

  public void removeOnSubscriptionsChangedListener(String pkg, IOnSubscriptionsChangedListener callback) {
    remove(callback);
  }

  /** listenWithEventList: recorded for the events asked, none of which happens. */
  public void listenWithEventList(boolean renounceFineLocationAccess, boolean renounceCoarseLocationAccess, int subId,
      String pkg, String featureId, IPhoneStateListener callback, int[] events, boolean notifyNow) {
    if (events == null || events.length == 0) remove(callback);
    else add(callback);
  }

  public void addCarrierConfigChangeListener(ICarrierConfigChangeListener listener, String pkg, String featureId) {
    add(listener);
  }

  public void removeCarrierConfigChangeListener(ICarrierConfigChangeListener listener, String pkg) {
    remove(listener);
  }

  public void addCarrierPrivilegesCallback(int phoneId, ICarrierPrivilegesCallback callback, String pkg,
      String featureId) {
    add(callback);
  }

  public void removeCarrierPrivilegesCallback(ICarrierPrivilegesCallback callback, String pkg) {
    remove(callback);
  }

  public void addSatelliteStateChangeListener(ISatelliteStateChangeListener listener, String pkg, String featureId) {
    add(listener);
  }

  public void removeSatelliteStateChangeListener(ISatelliteStateChangeListener listener, String pkg) {
    remove(listener);
  }
}
