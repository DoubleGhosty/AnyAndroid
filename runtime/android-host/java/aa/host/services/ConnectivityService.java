package aa.host.services;

import aa.host.Reflect;
import android.net.LinkProperties;
import android.net.Network;
import android.net.NetworkCapabilities;
import android.net.NetworkInfo;
import android.net.NetworkRequest;
import android.net.ProxyInfo;
import android.os.Binder;
import android.os.IBinder;
import android.os.Messenger;

/**
 * The "connectivity" service: ConnectivityService (packages/modules/Connectivity,
 * android-17.0.0_r1) for a device with no network known to it.
 *
 * <p>AnyAndroid has no netd and no network agent: no network is ever connected, so the active
 * network, its information, capabilities and link properties are null, there is no proxy, an
 * active network counts as metered (the conservative answer of isActiveNetworkMetered without a
 * network), data saver is off. Network requests and listens are accepted with
 * ConnectivityService's permission checks and NetworkRequest numbering, and are never satisfied.
 * Not done: the onUnavailable callback of a request with a timeout, pending-intent requests. The
 * process's sockets still reach the host's network (libcore over Winsock, permission INTERNET):
 * what this service reports is the model, not the host's connectivity.
 */
public final class ConnectivityService extends android.net.IConnectivityManager.Stub {
  private static final int PERMISSION_GRANTED = 0;
  private static final int TYPE_NONE = -1;
  private static final int NET_CAPABILITY_INTERNET = 12;
  /** ConnectivityManager.RESTRICT_BACKGROUND_STATUS_DISABLED: data saver off. */
  private static final int RESTRICT_BACKGROUND_STATUS_DISABLED = 1;

  private final PackageService packages;
  /** NetworkRequest.FIRST_REQUEST_ID. */
  private int nextNetworkRequestId = 1;

  public ConnectivityService(PackageService packages) {
    this.packages = packages;
  }

  private boolean holds(String permission) {
    int uid = Binder.getCallingUid();
    return uid == 1000 || uid == 0 || packages.checkUidPermission(permission, uid) == PERMISSION_GRANTED;
  }

  /** enforceAccessPermission: Context.enforceCallingOrSelfPermission(ACCESS_NETWORK_STATE, "ConnectivityService"). */
  private void enforceAccessPermission() {
    if (!holds("android.permission.ACCESS_NETWORK_STATE")) {
      throw new SecurityException("ConnectivityService: Neither user " + Binder.getCallingUid()
          + " nor current process has android.permission.ACCESS_NETWORK_STATE.");
    }
  }

  public Network getActiveNetwork() {
    enforceAccessPermission();
    return null;
  }

  public NetworkInfo getActiveNetworkInfo() {
    enforceAccessPermission();
    return null;
  }

  public NetworkInfo getNetworkInfo(int networkType) {
    enforceAccessPermission();
    return null;
  }

  public NetworkInfo getNetworkInfoForUid(Network network, int uid, boolean ignoreBlocked) {
    enforceAccessPermission();
    return null;
  }

  public NetworkInfo[] getAllNetworkInfo() {
    enforceAccessPermission();
    return new NetworkInfo[0];
  }

  public Network[] getAllNetworks() {
    enforceAccessPermission();
    return new Network[0];
  }

  public NetworkCapabilities getNetworkCapabilities(Network network, String callingPackageName,
      String callingAttributionTag) {
    enforceAccessPermission();
    return null;
  }

  public LinkProperties getLinkProperties(Network network) {
    enforceAccessPermission();
    return null;
  }

  public NetworkCapabilities[] getDefaultNetworkCapabilitiesForUser(int userId, String callingPackageName,
      String callingAttributionTag) {
    enforceAccessPermission();
    return new NetworkCapabilities[0];
  }

  /** Without an active network, the most conservative value. */
  public boolean isActiveNetworkMetered() {
    enforceAccessPermission();
    return true;
  }

  public ProxyInfo getProxyForNetwork(Network network) {
    return null;
  }

  public ProxyInfo getGlobalProxy() {
    return null;
  }

  public int getRestrictBackgroundStatusByCaller() {
    enforceAccessPermission();
    return RESTRICT_BACKGROUND_STATUS_DISABLED;
  }

  /** PermissionUtils.enforceAnyPermissionOf, for permissions only the system holds. */
  private static SecurityException anyOf(String... permissions) {
    return new SecurityException("Requires one of the following permissions: " + String.join(", ", permissions) + ".");
  }

  private synchronized int nextNetworkRequestId() {
    return nextNetworkRequestId++;
  }

  private static Object requestType(String name) {
    return Reflect.callStatic(Reflect.type("android.net.NetworkRequest$Type"), "valueOf", name);
  }

  private NetworkRequest newRequest(NetworkCapabilities nc, int legacyType, Object type) {
    return (NetworkRequest) Reflect.newInstance(Reflect.type("android.net.NetworkRequest"), nc, legacyType,
        nextNetworkRequestId(), type);
  }

  /**
   * requestNetwork: TRACK_DEFAULT follows the default request (internet), REQUEST and
   * RESERVATION need CHANGE_NETWORK_STATE (or WRITE_SETTINGS), LISTEN_FOR_BEST
   * ACCESS_NETWORK_STATE; the system's own types need the system's permissions.
   */
  public NetworkRequest requestNetwork(int asUid, NetworkCapabilities networkCapabilities, int reqTypeInt,
      Messenger messenger, int timeoutMs, IBinder binder, int legacyType, int callbackFlags,
      String callingPackageName, String callingAttributionTag, int declaredMethodsFlag, boolean bypass) {
    int callingUid = Binder.getCallingUid();
    if (asUid != -1 && callingUid != 1000) {
      throw anyOf("android.permission.NETWORK_SETTINGS", "android.permission.MAINLINE_NETWORK_STACK");
    }
    Object[] types = Reflect.type("android.net.NetworkRequest$Type").getEnumConstants();
    if (reqTypeInt < 0 || reqTypeInt >= types.length) {
      throw new IllegalArgumentException("Unsupported request type " + reqTypeInt);
    }
    String type = ((Enum<?>) types[reqTypeInt]).name();
    NetworkCapabilities nc;
    switch (type) {
      case "TRACK_DEFAULT":
        nc = new NetworkCapabilities();
        nc.addCapability(NET_CAPABILITY_INTERNET);
        enforceAccessPermission();
        break;
      case "REQUEST":
      case "RESERVATION":
        nc = new NetworkCapabilities(networkCapabilities);
        // enforceChangePermission (WRITE_SETTINGS: its app op keeps its default mode).
        if (!holds("android.permission.CHANGE_NETWORK_STATE") && !holds("android.permission.WRITE_SETTINGS")) {
          if (callingPackageName == null) throw new SecurityException("Calling package name is null.");
          throw new SecurityException(callingPackageName + " was not granted either of these permissions:"
              + "android.permission.CHANGE_NETWORK_STATE,android.permission.WRITE_SETTINGS.");
        }
        break;
      case "LISTEN_FOR_BEST":
        enforceAccessPermission();
        nc = new NetworkCapabilities(networkCapabilities);
        break;
      case "TRACK_SYSTEM_DEFAULT":
        throw anyOf("android.permission.NETWORK_SETTINGS", "android.permission.NETWORK_SETUP_WIZARD",
            "android.permission.MAINLINE_NETWORK_STACK", "android.permission.CONNECTIVITY_USE_RESTRICTED_NETWORKS");
      case "BACKGROUND_REQUEST":
        throw anyOf("android.permission.NETWORK_SETTINGS", "android.permission.NETWORK_STACK",
            "android.permission.MAINLINE_NETWORK_STACK");
      default:
        throw new IllegalArgumentException("Unsupported request type " + type);
    }
    if (timeoutMs < 0) throw new IllegalArgumentException("Bad timeout specified");
    return newRequest(nc, legacyType, types[reqTypeInt]);
  }

  public NetworkRequest listenForNetwork(NetworkCapabilities networkCapabilities, Messenger messenger, IBinder binder,
      int callbackFlags, String callingPackageName, String callingAttributionTag, int declaredMethodsFlag) {
    enforceAccessPermission();
    return newRequest(new NetworkCapabilities(networkCapabilities), TYPE_NONE, requestType("LISTEN"));
  }

  /** releaseNetworkRequest: nothing was ever satisfied, nothing to tear down. */
  public void releaseNetworkRequest(NetworkRequest networkRequest) {
    java.util.Objects.requireNonNull(networkRequest, "NetworkRequest cannot be null");
  }
}
