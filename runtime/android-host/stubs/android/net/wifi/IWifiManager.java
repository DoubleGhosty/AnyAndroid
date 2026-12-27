package android.net.wifi;

import android.net.DhcpInfo;
import android.os.Bundle;
import android.os.IBinder;
import android.os.WorkSource;
import com.android.wifi.x.com.android.modules.utils.ParceledListSlice;
import java.util.List;

public interface IWifiManager {
  abstract class Stub extends android.os.Binder implements IWifiManager {
    public Stub() {}
  }

  int getVerboseLoggingLevel();

  int getWifiEnabledState();

  int getWifiApEnabledState();

  boolean setWifiEnabled(String packageName, boolean enable);

  boolean isScanAlwaysAvailable();

  void addWifiStateChangedListener(IWifiStateChangedListener listener);

  void removeWifiStateChangedListener(IWifiStateChangedListener listener);

  boolean startScan(String packageName, String featureId);

  ParceledListSlice getScanResults(String callingPackage, String callingFeatureId);

  void registerScanResultsCallback(IScanResultsCallback callback);

  void unregisterScanResultsCallback(IScanResultsCallback callback);

  void registerSubsystemRestartCallback(ISubsystemRestartCallback callback);

  void unregisterSubsystemRestartCallback(ISubsystemRestartCallback callback);

  ParceledListSlice getConfiguredNetworks(String packageName, String featureId, boolean callerNetworksOnly);

  WifiInfo getConnectionInfo(String callingPackage, String callingFeatureId);

  DhcpInfo getDhcpInfo(String packageName);

  boolean isFeatureSupported(int feature);

  boolean is24GHzBandSupported();

  boolean is5GHzBandSupported();

  boolean is6GHzBandSupported();

  boolean is60GHzBandSupported();

  boolean isWifiStandardSupported(int standard);

  boolean acquireWifiLock(IBinder lock, int lockType, String tag, WorkSource ws, String packageName, Bundle extras);

  boolean releaseWifiLock(IBinder lock);

  void acquireMulticastLock(IBinder binder, String lockTag, String attributionTag, String packageName);

  void releaseMulticastLock(IBinder binder, String lockTag);

  boolean isMulticastEnabled();

  int addNetworkSuggestions(List networkSuggestions, String packageName, String featureId);

  int removeNetworkSuggestions(List networkSuggestions, String packageName, int action);

  ParceledListSlice getNetworkSuggestions(String packageName);
}
