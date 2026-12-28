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
 * android-17.0.0_r1) for a device on a wired network.
 *
 * <p>The process's sockets reach the host's network (libcore over Winsock, permission INTERNET):
 * the device has one network, an Ethernet network as EthernetNetworkFactory declares it
 * (interface eth0, not metered, validated), the default network, with the first netId of
 * NetIdManager (100). Its information, capabilities and link properties answer the getters; a
 * request or listen it satisfies (NetworkRequest.canBeSatisfiedBy) hears CALLBACK_AVAILABLE
 * with them, as ConnectivityService.callCallbackForRequest sends it, at once. There is no
 * proxy and data saver is off. Not done: the host's addresses, routes and DNS servers in the
 * link properties, a network lost when the host's is, the onUnavailable callback of a request
 * with a timeout, pending-intent requests.
 */
public final class ConnectivityService extends android.net.IConnectivityManager.Stub {
  private static final int PERMISSION_GRANTED = 0;

  /** getEnabledConnectivityManagerFeatures: none of the optional ConnectivityManager features. */
  public long getEnabledConnectivityManagerFeatures() {
    return 0;
  }

  private static final int TYPE_NONE = -1;
  /** ConnectivityManager.TYPE_ETHERNET, NetworkCapabilities.TRANSPORT_ETHERNET. */
  private static final int TYPE_ETHERNET = 9;
  private static final int TRANSPORT_ETHERNET = 3;
  /** NetIdManager.MIN_NET_ID: the first network's netId. */
  static final int NET_ID = 100;
  /** ConnectivityManager.CALLBACK_AVAILABLE. */
  private static final int CALLBACK_AVAILABLE = 2;
  // Capabilities of EthernetNetworkFactory's network once validated: NOT_METERED, INTERNET,
  // NOT_RESTRICTED, TRUSTED, NOT_VPN, VALIDATED, NOT_ROAMING, FOREGROUND, NOT_CONGESTED,
  // NOT_SUSPENDED, NOT_VCN_MANAGED.
  private static final int[] CAPABILITIES = {11, 12, 13, 14, 15, 16, 18, 19, 20, 21, 28};
  private static final int NET_CAPABILITY_INTERNET = 12;
  /** ConnectivityManager.RESTRICT_BACKGROUND_STATUS_DISABLED: data saver off (no "netpolicy" service). */
  private static final int RESTRICT_BACKGROUND_STATUS_DISABLED = 1;

  private final PackageService packages;
  /** NetworkRequest.FIRST_REQUEST_ID. */
  private int nextNetworkRequestId = 1;
  /** The requests and listens the network satisfies, until released. */
  private final java.util.Map<NetworkRequest, Messenger> satisfied = new java.util.HashMap<>();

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

  // --- The Ethernet network (a new object for each caller, as after Binder) ---

  static Network network() {
    return (Network) Reflect.newInstance(Reflect.type("android.net.Network"), NET_ID);
  }

  private static boolean isOurs(Network network) {
    return network != null && (Integer) Reflect.call(network, "getNetId") == NET_ID;
  }

  /** NetworkInfo of a connected Ethernet network (the legacy view: TYPE_ETHERNET, "ETHERNET"). */
  static NetworkInfo networkInfo() {
    NetworkInfo info = (NetworkInfo) Reflect.newInstance(Reflect.type("android.net.NetworkInfo"),
        TYPE_ETHERNET, 0, "ETHERNET", "");
    Object connected = Reflect.callStatic(Reflect.type("android.net.NetworkInfo$DetailedState"), "valueOf", "CONNECTED");
    Reflect.call(info, "setDetailedState", connected, null, null);
    Reflect.call(info, "setIsAvailable", true);
    return info;
  }

  static NetworkCapabilities capabilities() {
    NetworkCapabilities nc = new NetworkCapabilities();
    Reflect.call(nc, "addTransportType", TRANSPORT_ETHERNET);
    for (int c : CAPABILITIES) nc.addCapability(c);
    // EthernetNetworkFactory's default link speed (100 Mbit/s).
    Reflect.call(nc, "setLinkUpstreamBandwidthKbps", 100 * 1000);
    Reflect.call(nc, "setLinkDownstreamBandwidthKbps", 100 * 1000);
    return nc;
  }

  static LinkProperties linkProperties() {
    LinkProperties lp = (LinkProperties) Reflect.newInstance(Reflect.type("android.net.LinkProperties"));
    Reflect.call(lp, "setInterfaceName", "eth0");
    Reflect.call(lp, "setMtu", 1500);
    return lp;
  }

  public Network getActiveNetwork() {
    enforceAccessPermission();
    return network();
  }

  public Network getActiveNetworkForUid(int uid, boolean ignoreBlocked) {
    if (Binder.getCallingUid() != 1000) throw anyOf("android.permission.NETWORK_STACK", "android.permission.MAINLINE_NETWORK_STACK");
    return network();
  }

  public NetworkInfo getActiveNetworkInfo() {
    enforceAccessPermission();
    return networkInfo();
  }

  public NetworkInfo getActiveNetworkInfoForUid(int uid, boolean ignoreBlocked) {
    if (Binder.getCallingUid() != 1000) throw anyOf("android.permission.NETWORK_STACK", "android.permission.MAINLINE_NETWORK_STACK");
    return networkInfo();
  }

  public NetworkInfo getNetworkInfo(int networkType) {
    enforceAccessPermission();
    return networkType == TYPE_ETHERNET ? networkInfo() : null;
  }

  public Network getNetworkForType(int networkType) {
    enforceAccessPermission();
    return networkType == TYPE_ETHERNET ? network() : null;
  }

  public NetworkInfo getNetworkInfoForUid(Network network, int uid, boolean ignoreBlocked) {
    enforceAccessPermission();
    return isOurs(network) ? networkInfo() : null;
  }

  public NetworkInfo[] getAllNetworkInfo() {
    enforceAccessPermission();
    return new NetworkInfo[] {networkInfo()};
  }

  public Network[] getAllNetworks() {
    enforceAccessPermission();
    return new Network[] {network()};
  }

  public boolean isNetworkSupported(int networkType) {
    enforceAccessPermission();
    return networkType == TYPE_ETHERNET;
  }

  public NetworkCapabilities getNetworkCapabilities(Network network, String callingPackageName,
      String callingAttributionTag) {
    enforceAccessPermission();
    return isOurs(network) ? capabilities() : null;
  }

  public LinkProperties getActiveLinkProperties() {
    enforceAccessPermission();
    return linkProperties();
  }

  public LinkProperties getLinkPropertiesForType(int networkType) {
    enforceAccessPermission();
    return networkType == TYPE_ETHERNET ? linkProperties() : null;
  }

  public LinkProperties getLinkProperties(Network network) {
    enforceAccessPermission();
    return isOurs(network) ? linkProperties() : null;
  }

  public NetworkCapabilities[] getDefaultNetworkCapabilitiesForUser(int userId, String callingPackageName,
      String callingAttributionTag) {
    enforceAccessPermission();
    return new NetworkCapabilities[] {capabilities()};
  }

  /** Ethernet is not metered. */
  public boolean isActiveNetworkMetered() {
    enforceAccessPermission();
    return false;
  }

  public boolean isDefaultNetworkActive() {
    return true;
  }

  public ProxyInfo getProxyForNetwork(Network network) {
    return null;
  }

  public ProxyInfo getGlobalProxy() {
    return null;
  }

  /**
   * getRestrictBackgroundStatusByCaller: the caller's status from the "netpolicy" service, asked
   * with ConnectivityService's own identity (NetworkPolicyManager.getRestrictBackgroundStatus).
   */
  public int getRestrictBackgroundStatusByCaller() {
    enforceAccessPermission();
    Object policy = android.os.ServiceManager.getService("netpolicy");
    return policy instanceof NetworkPolicyService
        ? ((NetworkPolicyService) policy).restrictBackgroundStatus(Binder.getCallingUid())
        : RESTRICT_BACKGROUND_STATUS_DISABLED;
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
    return track(newRequest(nc, legacyType, types[reqTypeInt]), messenger);
  }

  /**
   * A request or listen the network satisfies: CALLBACK_AVAILABLE with the network, its
   * capabilities and link properties, not blocked (ConnectivityService.callCallbackForRequest).
   * Queued on the callback's handler: ConnectivityManager records the callback before it runs.
   */
  private NetworkRequest track(NetworkRequest request, Messenger messenger) {
    if (messenger == null || !(Boolean) Reflect.call(request, "canBeSatisfiedBy", capabilities())) return request;
    synchronized (satisfied) {
      satisfied.put(request, messenger);
    }
    android.os.Bundle data = new android.os.Bundle();
    Reflect.call(data, "putParcelable", "NetworkRequest", request);
    Reflect.call(data, "putParcelable", "Network", network());
    Reflect.call(data, "putParcelable", "NetworkCapabilities", capabilities());
    Reflect.call(data, "putParcelable", "LinkProperties", linkProperties());
    Object msg = Reflect.callStatic(Reflect.type("android.os.Message"), "obtain");
    Reflect.set(msg, "what", CALLBACK_AVAILABLE);
    Reflect.set(msg, "arg1", 0);
    Reflect.call(msg, "setData", data);
    Reflect.call(messenger, "send", msg);
    return request;
  }

  public NetworkRequest listenForNetwork(NetworkCapabilities networkCapabilities, Messenger messenger, IBinder binder,
      int callbackFlags, String callingPackageName, String callingAttributionTag, int declaredMethodsFlag) {
    enforceAccessPermission();
    return track(newRequest(new NetworkCapabilities(networkCapabilities), TYPE_NONE, requestType("LISTEN")), messenger);
  }

  /** releaseNetworkRequest: no callback after it (the network is never lost: nothing to send). */
  public void releaseNetworkRequest(NetworkRequest networkRequest) {
    java.util.Objects.requireNonNull(networkRequest, "NetworkRequest cannot be null");
    synchronized (satisfied) {
      satisfied.remove(networkRequest);
    }
  }

  /**
   * reportNetworkConnectivity: an application says whether it reached the Internet (null: by the
   * default network). handleReportNetworkConnectivity ignores an unknown network and a report that
   * matches the validated state; one that contradicts it has the network validated again. There is
   * no NetworkMonitor here: the network stays validated, as after a check that succeeds.
   */
  @Override
  public void reportNetworkConnectivity(Network network, boolean hasConnectivity) {
    enforceAccessPermission();
    if (!holds("android.permission.INTERNET")) {
      throw new SecurityException("ConnectivityService: Neither user " + Binder.getCallingUid()
          + " nor current process has android.permission.INTERNET.");
    }
    if ((network == null || isOurs(network)) && !hasConnectivity) {
      System.err.println("I/ConnectivityService: [AnyAndroid] reportNetworkConnectivity(" + NET_ID + ", false) by "
          + Binder.getCallingUid() + " : réseau non revalidé, il reste valide");
    }
  }
}
