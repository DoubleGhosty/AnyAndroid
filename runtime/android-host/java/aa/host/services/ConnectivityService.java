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
 * android-17.0.0_r1) for a device on a wired network, which is the PC's.
 *
 * <p>The process's sockets reach the host's network (libcore over Winsock, permission INTERNET):
 * the device has one network at most, an Ethernet network as EthernetNetworkFactory declares it,
 * the default network, there while Windows has a default route (host_network.cpp). Its link
 * properties are the interface's: name, MTU, addresses, routes, DNS servers, domain. It is
 * validated when Windows reached the Internet through it, or, when Windows doubts it, when
 * NetworkMonitor's own probe does; behind a sign-in page it is a captive portal; metered or
 * roaming when Windows says so. A network that comes back, or gives other addresses, is another
 * one, with the next netId of NetIdManager.
 *
 * <p>Requests and listens hear what ConnectivityService sends them (callCallbackForRequest):
 * CALLBACK_AVAILABLE with the network it satisfies, CAP_CHANGED, IP_CHANGED, LOST, and UNAVAIL
 * for a request nothing satisfied in time; a pending intent is sent once. CONNECTIVITY_ACTION is
 * broadcast, sticky, at each connection and loss (sendLegacyNetworkBroadcast), and jobs follow.
 * There is no proxy and data saver is off. Not done: a report of reportNetworkConnectivity does
 * not have the network validated again; a VPN is the wired network, not a network over it.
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
  /** NetIdManager: MIN_NET_ID, the first network's netId, and MAX_NET_ID. */
  private static final int MIN_NET_ID = 100, MAX_NET_ID = 65535 - 0x0400;
  /** ConnectivityManager.CALLBACK_*. */
  private static final int CALLBACK_AVAILABLE = 2, CALLBACK_LOST = 4, CALLBACK_UNAVAIL = 5, CALLBACK_CAP_CHANGED = 6,
      CALLBACK_IP_CHANGED = 7;
  // Capabilities of EthernetNetworkFactory's network: INTERNET, NOT_RESTRICTED, TRUSTED, NOT_VPN,
  // FOREGROUND, NOT_CONGESTED, NOT_SUSPENDED, NOT_VCN_MANAGED; the others are the host's to say.
  private static final int[] CAPABILITIES = {12, 13, 14, 15, 19, 20, 21, 28};
  private static final int NET_CAPABILITY_NOT_METERED = 11, NET_CAPABILITY_VALIDATED = 16, NET_CAPABILITY_CAPTIVE_PORTAL = 17,
      NET_CAPABILITY_NOT_ROAMING = 18;
  /** NL_NETWORK_CONNECTIVITY_LEVEL_HINT and NL_NETWORK_CONNECTIVITY_COST_HINT. */
  private static final int LEVEL_UNKNOWN = 0, LEVEL_NONE = 1, LEVEL_INTERNET = 3, LEVEL_CONSTRAINED = 4;
  private static final int COST_FIXED = 2, COST_VARIABLE = 3;
  /** NetworkMonitor: INITIAL_REEVALUATE_DELAY_MS, MAX_REEVALUATE_DELAY_MS and SOCKET_TIMEOUT_MS. */
  private static final int FIRST_RETRY_MS = 1000, LAST_RETRY_MS = 10 * 60 * 1000, PROBE_TIMEOUT_MS = 10000;
  /** NetworkMonitor.CAPTIVE_PORTAL_REEVALUATE_DELAY_MS. */
  private static final int PORTAL_RETRY_MS = 10 * 60 * 1000;
  /** config_captive_portal_http_urls of NetworkStack: answers 204 when the Internet is there. */
  private static final String PROBE_URL = "http://connectivitycheck.gstatic.com/generate_204";
  /** CONNECTIVITY_RELEASE_PENDING_INTENT_DELAY_MS's default. */
  private static final int RELEASE_PENDING_INTENT_MS = 5000;
  private static final int FLAG_RECEIVER_REGISTERED_ONLY_BEFORE_BOOT = 0x04000000;
  private static final int NET_CAPABILITY_INTERNET = 12;
  /** ConnectivityManager.RESTRICT_BACKGROUND_STATUS_DISABLED: data saver off (no "netpolicy" service). */
  private static final int RESTRICT_BACKGROUND_STATUS_DISABLED = 1;

  /** A connected network, what NetworkAgentInfo holds of it. An update replaces it whole. */
  private static final class Agent {
    final int netId;
    /** Windows' index of its interface. */
    final int index;
    /** How far it reaches (LEVEL_*), as Windows says or, when it doubts, as the probe found. */
    final int level;
    /** The address the probe asks, null when Windows is sure. */
    final String probe;
    final NetworkCapabilities capabilities;
    final LinkProperties link;

    Agent(int netId, int index, int level, String probe, NetworkCapabilities capabilities, LinkProperties link) {
      this.netId = netId;
      this.index = index;
      this.level = level;
      this.probe = probe;
      this.capabilities = capabilities;
      this.link = link;
    }
  }

  /** NetworkRequestInfo: a request or listen, until released. */
  private static final class Request {
    final NetworkRequest request;
    final Messenger messenger;
    final android.app.PendingIntent operation;
    final boolean listen;
    /** The client's, whose process the request ends with. */
    IBinder binder;
    IBinder.DeathRecipient death;
    boolean satisfied;
    boolean sent;

    Request(NetworkRequest request, Messenger messenger, android.app.PendingIntent operation, boolean listen) {
      this.request = request;
      this.messenger = messenger;
      this.operation = operation;
      this.listen = listen;
    }

    boolean satisfiedBy(Agent agent) {
      return agent != null && (Boolean) Reflect.call(request, "canBeSatisfiedBy", agent.capabilities);
    }
  }

  /** The device's network, null without one. */
  private static volatile Agent sAgent;

  private final PackageService packages;
  private final ActivityService activity;
  /** NetworkRequest.FIRST_REQUEST_ID. */
  private int nextNetworkRequestId = 1;
  private int lastNetId = MIN_NET_ID - 1;
  /** The requests, in their order; its lock keeps their callbacks in order. */
  private final java.util.Map<NetworkRequest, Request> requests = new java.util.LinkedHashMap<>();
  private java.util.Timer timer;
  private volatile Runnable listener = () -> {};
  private volatile boolean started;

  public ConnectivityService(PackageService packages, ActivityService activity) {
    this.packages = packages;
    this.activity = activity;
    update(nativeState(), LEVEL_UNKNOWN);
  }

  // --- The host's network ---

  /** What Windows says of its default route's interface, line by line, or null without one (host_network.cpp). */
  private static native String[] nativeState();

  /** Waits for a change since the one numbered `seen`, and gives the last one's number. */
  private static native long nativeAwaitChange(long seen, long timeoutMs);

  private static native void nativeSimulate(boolean on, String[] state);

  /** For the tests, which cannot unplug the PC: while `on`, `state` instead of Windows' (see host_network.cpp). */
  public static void simulate(boolean on, String[] state) {
    nativeSimulate(on, state);
  }

  /**
   * Follows the host's network, as EthernetTracker and NetworkMonitor do the device's. `change` runs after each change:
   * a capability gained or lost, the network lost or back.
   */
  public static void start(ConnectivityService service, Runnable change) {
    service.listener = change;
    service.monitor();
  }

  private void monitor() {
    started = true;
    Thread t = new Thread(() -> {
      long seen = 0;
      long retry = 0;
      while (true) {
        long change = nativeAwaitChange(seen, retry);
        if (change != seen) retry = 0;
        seen = change;
        String[] state = nativeState();
        update(state, LEVEL_UNKNOWN);  // told at once; what the probe finds, once it has answered
        Agent agent = sAgent;
        if (agent == null || agent.probe == null) {
          retry = 0;
          continue;
        }
        int found = probe(agent.probe);
        update(state, found);
        // NetworkMonitor.EvaluatingState: twice as long after each failure.
        retry = found == LEVEL_INTERNET ? 0 : found == LEVEL_CONSTRAINED ? PORTAL_RETRY_MS
            : retry == 0 ? FIRST_RETRY_MS : Math.min(2 * retry, LAST_RETRY_MS);
      }
    }, "ConnectivityServiceThread");
    t.setDaemon(true);
    t.start();
  }

  /**
   * NetworkMonitor.sendHttpProbe: `url` answers 204 when the Internet is there (or 200 and nothing,
   * a proxy's way); another page or a redirection is a sign-in page's.
   */
  private static int probe(String url) {
    java.net.HttpURLConnection connection = null;
    try {
      connection = (java.net.HttpURLConnection) new java.net.URL(url).openConnection();
      connection.setInstanceFollowRedirects(false);
      connection.setConnectTimeout(PROBE_TIMEOUT_MS);
      connection.setReadTimeout(PROBE_TIMEOUT_MS);
      connection.setUseCaches(false);
      int code = connection.getResponseCode();
      if (code == 204 || (code == 200 && connection.getContentLength() == 0)) return LEVEL_INTERNET;
      return code >= 200 && code <= 399 ? LEVEL_CONSTRAINED : LEVEL_NONE;
    } catch (java.io.IOException | RuntimeException e) {
      return LEVEL_NONE;
    } finally {
      if (connection != null) connection.disconnect();
    }
  }

  private static java.net.InetAddress address(String text) {
    return (java.net.InetAddress) Reflect.callStatic(java.net.InetAddress.class, "parseNumericAddress", text);
  }

  private static Object prefix(java.net.InetAddress address, int length) {
    return Reflect.newInstance(Reflect.type("android.net.IpPrefix"), address, length);
  }

  /** The network `state` describes, without its netId; `found`: what the probe found, LEVEL_UNKNOWN before it. */
  private static Agent agent(String[] state, int found) {
    LinkProperties lp = new LinkProperties();
    String itf = "";
    int index = 0, level = LEVEL_UNKNOWN, cost = 0;
    boolean roaming = false;
    String url = PROBE_URL;
    for (String line : state) {
      String[] f = line.split(" ");
      switch (f[0]) {
        case "interface":
          itf = f[1];
          Reflect.call(lp, "setInterfaceName", itf);
          Reflect.call(lp, "setMtu", Integer.parseInt(f[2]));
          index = Integer.parseInt(f[3]);
          break;
        case "hint":
          level = Integer.parseInt(f[1]);
          cost = Integer.parseInt(f[2]);
          roaming = !f[3].equals("0");
          break;
        case "address": {
          int slash = f[1].indexOf('/');
          java.net.InetAddress a = address(f[1].substring(0, slash));
          int length = Integer.parseInt(f[1].substring(slash + 1));
          Reflect.call(lp, "addLinkAddress", Reflect.newInstance(Reflect.type("android.net.LinkAddress"), a, length));
          if (length < a.getAddress().length * 8) route(lp, prefix(a, length), null, itf);  // the directly connected one
          break;
        }
        case "gateway4":
        case "gateway6": {
          java.net.InetAddress any = address(f[0].endsWith("4") ? "0.0.0.0" : "::");
          route(lp, prefix(any, 0), f[1].equals("-") ? null : address(f[1]), itf);
          break;
        }
        case "dns":
          Reflect.call(lp, "addDnsServer", address(f[1]));
          break;
        case "domains":
          Reflect.call(lp, "setDomains", f[1]);
          break;
        case "probe":  // of a simulated state: another address to ask
          url = f[1];
          break;
        default:
          throw new IllegalStateException("[AnyAndroid] réseau de l'hôte : " + line);
      }
    }
    NetworkCapabilities nc = new NetworkCapabilities();
    Reflect.call(nc, "addTransportType", TRANSPORT_ETHERNET);
    for (int c : CAPABILITIES) nc.addCapability(c);
    if (cost != COST_FIXED && cost != COST_VARIABLE) nc.addCapability(NET_CAPABILITY_NOT_METERED);
    if (!roaming) nc.addCapability(NET_CAPABILITY_NOT_ROAMING);
    // EthernetNetworkFactory's default link speed (100 Mbit/s).
    Reflect.call(nc, "setLinkUpstreamBandwidthKbps", 100 * 1000);
    Reflect.call(nc, "setLinkDownstreamBandwidthKbps", 100 * 1000);
    if (level == LEVEL_UNKNOWN) level = LEVEL_INTERNET;  // a Windows that does not say
    if (level == LEVEL_INTERNET || level == LEVEL_CONSTRAINED) return new Agent(0, index, level, null, nc, lp);
    return new Agent(0, index, found, url, nc, lp);
  }

  /** `agent` with its number, and the capabilities of what it reaches. */
  private static Agent connected(Agent agent, int netId, int level) {
    if (level == LEVEL_INTERNET) agent.capabilities.addCapability(NET_CAPABILITY_VALIDATED);
    if (level == LEVEL_CONSTRAINED) agent.capabilities.addCapability(NET_CAPABILITY_CAPTIVE_PORTAL);
    return new Agent(netId, agent.index, level, agent.probe, agent.capabilities, agent.link);
  }

  /** The addresses that a network gave: the link-local ones are the interface's own. */
  private static java.util.Set<Object> given(Agent agent) {
    java.util.Set<Object> out = new java.util.HashSet<>();
    for (Object a : (java.util.List<?>) Reflect.call(agent.link, "getLinkAddresses")) {
      java.net.InetAddress address = (java.net.InetAddress) Reflect.call(a, "getAddress");
      if (!address.isLinkLocalAddress()) out.add(address);
    }
    return out;
  }

  /** The same interface, with an address it had: another Wi-Fi or a cable moved is another network. */
  private static boolean sameNetwork(Agent a, Agent b) {
    if (a == null || b == null || a.index != b.index) return false;
    java.util.Set<Object> x = given(a), y = given(b);
    return (x.isEmpty() && y.isEmpty()) || !java.util.Collections.disjoint(x, y);
  }

  private static void route(LinkProperties lp, Object destination, java.net.InetAddress gateway, String itf) {
    Reflect.call(lp, "addRoute", Reflect.newInstance(Reflect.type("android.net.RouteInfo"), destination, gateway, itf));
  }

  /** NetIdManager.reserveNetId: the one after the last, so that a network gone is not taken for the one there. */
  private int reserveNetId() {
    lastNetId = lastNetId < MAX_NET_ID ? lastNetId + 1 : MIN_NET_ID;
    return lastNetId;
  }

  /**
   * The host's network is now `state`: the one there lost (disconnectAndDestroyNetwork), a new one
   * (updateNetworkInfo, connected), or its changes (updateCapabilities, updateLinkProperties).
   * `found`: what the probe found of it, LEVEL_UNKNOWN before it, when what was known stays.
   */
  private void update(String[] state, int found) {
    Agent old = sAgent;
    Agent now = state == null ? null : agent(state, found);
    boolean same = sameNetwork(old, now);
    if (same) {
      now = connected(now, old.netId, now.level == LEVEL_UNKNOWN ? old.level : now.level);
    } else if (now != null) {
      now = connected(now, reserveNetId(), now.level);
    }
    boolean capabilities = !same || !now.capabilities.equals(old.capabilities);
    boolean link = !same || !now.link.equals(old.link);
    if ((capabilities || link) && (old != null || now != null)) {
      synchronized (requests) {
        if (old != null && !same) {
          sAgent = null;
          notifyCallbacks(old, CALLBACK_LOST);
          for (Request r : requests.values()) r.satisfied = false;
        }
        sAgent = now;
        if (same && link) notifyCallbacks(now, CALLBACK_IP_CHANGED);
        if (same && capabilities) {
          // rematchAllNetworksAndRequests, then CAP_CHANGED for those the network still satisfies.
          for (Request r : requests.values()) {
            if (r.satisfied && !r.satisfiedBy(now)) {
              send(r, now, CALLBACK_LOST);
              r.satisfied = false;
            }
          }
          notifyCallbacks(now, CALLBACK_CAP_CHANGED);
        }
        if (now != null && capabilities) {
          for (Request r : new java.util.ArrayList<>(requests.values())) match(r);
        }
      }
      if (old != null && !same) broadcast(old, false);
      if (now != null && !same) broadcast(now, true);
      listener.run();
    } else {
      sAgent = now;  // its level may be known better
    }
  }

  /** sendLegacyNetworkBroadcast: CONNECTIVITY_ACTION, sticky; manifest receivers up to API 23 only. */
  private void broadcast(Agent agent, boolean connected) {
    android.content.Intent intent = new android.content.Intent("android.net.conn.CONNECTIVITY_CHANGE");
    android.os.Bundle extras = new android.os.Bundle();
    Reflect.call(extras, "putParcelable", "networkInfo", networkInfo(connected));
    extras.putInt("networkType", TYPE_ETHERNET);
    if (!connected) extras.putBoolean("noConnectivity", true);
    extras.putInt("inetCondition", connected && agent.level == LEVEL_INTERNET ? 100 : 0);
    intent.putExtras(extras);
    intent.addFlags(FLAG_RECEIVER_REGISTERED_ONLY_BEFORE_BOOT);
    activity.sendStickySystemBroadcast(intent, started ? 23 : 0);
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

  // --- The Ethernet network (new objects for each caller, as after Binder) ---

  private static Network network(int netId) {
    return (Network) Reflect.newInstance(Reflect.type("android.net.Network"), netId);
  }

  /** The device's network, null without one. */
  static Network network() {
    Agent agent = sAgent;
    return agent == null ? null : network(agent.netId);
  }

  /** Whether the device's network satisfies `request`. */
  static boolean satisfies(NetworkRequest request) {
    Agent agent = sAgent;
    return agent != null && (Boolean) Reflect.call(request, "canBeSatisfiedBy", agent.capabilities);
  }

  private static Agent agentOf(Network network) {
    Agent agent = sAgent;
    return agent != null && network != null && (Integer) Reflect.call(network, "getNetId") == agent.netId ? agent : null;
  }

  /** NetworkInfo of the Ethernet network (the legacy view: TYPE_ETHERNET, "ETHERNET"), or makeFakeNetworkInfo's. */
  private static NetworkInfo networkInfo(boolean connected) {
    NetworkInfo info = (NetworkInfo) Reflect.newInstance(Reflect.type("android.net.NetworkInfo"),
        TYPE_ETHERNET, 0, "ETHERNET", "");
    Object state = Reflect.callStatic(Reflect.type("android.net.NetworkInfo$DetailedState"), "valueOf",
        connected ? "CONNECTED" : "DISCONNECTED");
    Reflect.call(info, "setDetailedState", state, null, null);
    Reflect.call(info, "setIsAvailable", true);
    return info;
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
    return sAgent == null ? null : networkInfo(true);
  }

  public NetworkInfo getActiveNetworkInfoForUid(int uid, boolean ignoreBlocked) {
    if (Binder.getCallingUid() != 1000) throw anyOf("android.permission.NETWORK_STACK", "android.permission.MAINLINE_NETWORK_STACK");
    return sAgent == null ? null : networkInfo(true);
  }

  public NetworkInfo getNetworkInfo(int networkType) {
    enforceAccessPermission();
    return networkType == TYPE_ETHERNET ? networkInfo(sAgent != null) : null;
  }

  public Network getNetworkForType(int networkType) {
    enforceAccessPermission();
    return networkType == TYPE_ETHERNET ? network() : null;
  }

  public NetworkInfo getNetworkInfoForUid(Network network, int uid, boolean ignoreBlocked) {
    enforceAccessPermission();
    return agentOf(network) != null ? networkInfo(true) : null;
  }

  public NetworkInfo[] getAllNetworkInfo() {
    enforceAccessPermission();
    return new NetworkInfo[] {networkInfo(sAgent != null)};
  }

  public Network[] getAllNetworks() {
    enforceAccessPermission();
    Network network = network();
    return network == null ? new Network[0] : new Network[] {network};
  }

  public boolean isNetworkSupported(int networkType) {
    enforceAccessPermission();
    return networkType == TYPE_ETHERNET;
  }

  public NetworkCapabilities getNetworkCapabilities(Network network, String callingPackageName,
      String callingAttributionTag) {
    enforceAccessPermission();
    Agent agent = agentOf(network);
    return agent != null ? new NetworkCapabilities(agent.capabilities) : null;
  }

  private static LinkProperties copy(Agent agent) {
    return agent == null ? null : new LinkProperties(agent.link);
  }

  public LinkProperties getActiveLinkProperties() {
    enforceAccessPermission();
    return copy(sAgent);
  }

  public LinkProperties getLinkPropertiesForType(int networkType) {
    enforceAccessPermission();
    return networkType == TYPE_ETHERNET ? copy(sAgent) : null;
  }

  public LinkProperties getLinkProperties(Network network) {
    enforceAccessPermission();
    return copy(agentOf(network));
  }

  public NetworkCapabilities[] getDefaultNetworkCapabilitiesForUser(int userId, String callingPackageName,
      String callingAttributionTag) {
    enforceAccessPermission();
    Agent agent = sAgent;
    return agent == null ? new NetworkCapabilities[0] : new NetworkCapabilities[] {new NetworkCapabilities(agent.capabilities)};
  }

  /** Metered as Windows says; without a network, "the most conservative value". */
  public boolean isActiveNetworkMetered() {
    enforceAccessPermission();
    Agent agent = sAgent;
    return agent == null || !(Boolean) Reflect.call(agent.capabilities, "hasCapability", NET_CAPABILITY_NOT_METERED);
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

  /** enforceChangePermission (WRITE_SETTINGS: its app op keeps its default mode). */
  private void enforceChangePermission(String callingPackageName) {
    if (!holds("android.permission.CHANGE_NETWORK_STATE") && !holds("android.permission.WRITE_SETTINGS")) {
      if (callingPackageName == null) throw new SecurityException("Calling package name is null.");
      throw new SecurityException(callingPackageName + " was not granted either of these permissions:"
          + "android.permission.CHANGE_NETWORK_STATE,android.permission.WRITE_SETTINGS.");
    }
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
        enforceChangePermission(callingPackageName);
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
    NetworkRequest request = newRequest(nc, legacyType, types[reqTypeInt]);
    register(new Request(request, messenger, null, false), binder);
    if (timeoutMs > 0) later(() -> timedOut(request), timeoutMs);
    return request;
  }

  // --- Callbacks ---

  /** handleRegisterNetworkRequest; the request goes when its process does. */
  private void register(Request r, IBinder binder) {
    synchronized (requests) {
      requests.put(r.request, r);
      match(r);
    }
    if (binder == null) return;
    r.binder = binder;
    r.death = () -> releaseNetworkRequest(r.request);
    try {
      binder.linkToDeath(r.death, 0);
    } catch (android.os.RemoteException e) {
      releaseNetworkRequest(r.request);
    }
  }

  /** The network, if it satisfies a request that had none: notifyNetworkAvailable. */
  private void match(Request r) {
    Agent agent = sAgent;
    if (r.satisfied || !r.satisfiedBy(agent)) return;
    r.satisfied = true;
    if (r.operation != null) {
      if (!r.sent) sendIntent(r, agent);
    } else {
      send(r, agent, CALLBACK_AVAILABLE);
    }
  }

  /** notifyNetworkCallbacks: to the requests and listens the network satisfies. */
  private void notifyCallbacks(Agent agent, int what) {
    for (Request r : requests.values()) {
      if (r.satisfied && r.operation == null) send(r, agent, what);
    }
  }

  /**
   * callCallbackForRequest: the network, its capabilities and link properties, not blocked. Queued
   * on the callback's handler: ConnectivityManager records the callback before it runs.
   */
  private static void send(Request r, Agent agent, int what) {
    if (r.messenger == null) return;
    android.os.Bundle data = new android.os.Bundle();
    Reflect.call(data, "putParcelable", "NetworkRequest", r.request);
    if (agent != null) Reflect.call(data, "putParcelable", "Network", network(agent.netId));
    if (what == CALLBACK_AVAILABLE || what == CALLBACK_CAP_CHANGED) {
      Reflect.call(data, "putParcelable", "NetworkCapabilities", new NetworkCapabilities(agent.capabilities));
    }
    if (what == CALLBACK_AVAILABLE || what == CALLBACK_IP_CHANGED) {
      Reflect.call(data, "putParcelable", "LinkProperties", copy(agent));
    }
    Object msg = Reflect.callStatic(Reflect.type("android.os.Message"), "obtain");
    Reflect.set(msg, "what", what);
    Reflect.set(msg, "arg1", 0);
    Reflect.call(msg, "setData", data);
    try {
      Reflect.call(r.messenger, "send", msg);
    } catch (RuntimeException e) {
      // "may occur naturally in the race of binder death"
      System.err.println("E/ConnectivityService: RemoteException caught trying to send a callback msg for " + r.request);
    }
  }

  /** sendPendingIntentForRequest: once; a request is released soon after, a listen stays. */
  private void sendIntent(Request r, Agent agent) {
    r.sent = true;
    android.os.Bundle extras = new android.os.Bundle();
    Reflect.call(extras, "putParcelable", "android.net.extra.NETWORK", network(agent.netId));
    Reflect.call(extras, "putParcelable", "android.net.extra.NETWORK_REQUEST", r.request);
    android.content.IIntentSender target = (android.content.IIntentSender) Reflect.call(r.operation, "getTarget");
    int result = activity.sendIntentSender(null, target, null, 0, new android.content.Intent().putExtras(extras), null, null,
        null, null);
    if (result < 0) {  // canceled
      later(() -> releaseNetworkRequest(r.request), 0);
    } else if (!r.listen) {
      later(() -> releaseNetworkRequest(r.request), RELEASE_PENDING_INTENT_MS);
    }
  }

  private synchronized void later(Runnable work, long delayMs) {
    if (timer == null) timer = new java.util.Timer("ConnectivityServiceTimer", true);
    timer.schedule(new java.util.TimerTask() {
      @Override
      public void run() {
        work.run();
      }
    }, delayMs);
  }

  /** handleTimedOutNetworkRequest: nothing satisfied the request in time, it is over (onUnavailable). */
  private void timedOut(NetworkRequest request) {
    synchronized (requests) {
      Request r = requests.get(request);
      if (r == null || r.satisfied) return;
      requests.remove(request);
      send(r, null, CALLBACK_UNAVAIL);
    }
  }

  public NetworkRequest listenForNetwork(NetworkCapabilities networkCapabilities, Messenger messenger, IBinder binder,
      int callbackFlags, String callingPackageName, String callingAttributionTag, int declaredMethodsFlag) {
    enforceAccessPermission();
    NetworkRequest request = newRequest(new NetworkCapabilities(networkCapabilities), TYPE_NONE, requestType("LISTEN"));
    register(new Request(request, messenger, null, true), binder);
    return request;
  }

  public NetworkRequest pendingRequestForNetwork(NetworkCapabilities networkCapabilities, android.app.PendingIntent operation,
      String callingPackageName, String callingAttributionTag) {
    java.util.Objects.requireNonNull(operation, "PendingIntent cannot be null.");
    enforceChangePermission(callingPackageName);
    return registerIntent(new NetworkCapabilities(networkCapabilities), operation, false);
  }

  public void pendingListenForNetwork(NetworkCapabilities networkCapabilities, android.app.PendingIntent operation,
      String callingPackageName, String callingAttributionTag) {
    java.util.Objects.requireNonNull(operation, "PendingIntent cannot be null.");
    enforceAccessPermission();
    registerIntent(new NetworkCapabilities(networkCapabilities), operation, true);
  }

  /** handleRegisterNetworkRequestWithIntent: replaces the request of the same pending intent. */
  private NetworkRequest registerIntent(NetworkCapabilities nc, android.app.PendingIntent operation, boolean listen) {
    NetworkRequest request = newRequest(nc, TYPE_NONE, requestType(listen ? "LISTEN" : "REQUEST"));
    synchronized (requests) {
      releasePendingNetworkRequest(operation);
      register(new Request(request, null, operation, listen), null);
    }
    return request;
  }

  public void releasePendingNetworkRequest(android.app.PendingIntent operation) {
    java.util.Objects.requireNonNull(operation, "PendingIntent cannot be null.");
    synchronized (requests) {
      requests.values().removeIf(r -> operation.equals(r.operation));
    }
  }

  /** releaseNetworkRequest: no callback after it. */
  public void releaseNetworkRequest(NetworkRequest networkRequest) {
    java.util.Objects.requireNonNull(networkRequest, "NetworkRequest cannot be null");
    Request r;
    synchronized (requests) {
      r = requests.remove(networkRequest);
    }
    if (r != null && r.death != null) r.binder.unlinkToDeath(r.death, 0);
  }

  /**
   * reportNetworkConnectivity: an application says whether it reached the Internet (null: by the
   * default network). handleReportNetworkConnectivity ignores an unknown network and a report that
   * matches the validated state; one that contradicts it has the network validated again. Not
   * here: the network stays as Windows sees it.
   */
  @Override
  public void reportNetworkConnectivity(Network network, boolean hasConnectivity) {
    enforceAccessPermission();
    if (!holds("android.permission.INTERNET")) {
      throw new SecurityException("ConnectivityService: Neither user " + Binder.getCallingUid()
          + " nor current process has android.permission.INTERNET.");
    }
    Agent agent = network == null ? sAgent : agentOf(network);
    if (agent != null && !hasConnectivity) {
      System.err.println("I/ConnectivityService: [AnyAndroid] reportNetworkConnectivity(" + agent.netId + ", false) by "
          + Binder.getCallingUid() + " : réseau non revalidé, il reste valide");
    }
  }
}
