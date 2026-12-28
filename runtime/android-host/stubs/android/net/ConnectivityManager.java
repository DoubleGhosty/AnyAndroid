package android.net;

// Declaration of the framework class for javac only (see ../../../README.md).
public class ConnectivityManager {
  public static Network getProcessDefaultNetwork() {
    return null;
  }

  public static class NetworkCallback {
    public NetworkCallback() {}
    public void onAvailable(Network network) {}
    public void onLost(Network network) {}

    public void onUnavailable() {}

    public void onCapabilitiesChanged(Network network, NetworkCapabilities networkCapabilities) {}
    public void onLinkPropertiesChanged(Network network, LinkProperties linkProperties) {}
    public void onBlockedStatusChanged(Network network, boolean blocked) {}
  }
}
