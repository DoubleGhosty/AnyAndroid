package aa.host.services;

/**
 * The "network_management" service (NetworkManagementService) without netd: no bandwidth
 * control (no eBPF data accounting: Settings shows no data usage), firewall off, the loopback
 * interface only.
 */
public final class NetworkManagementService extends android.os.INetworkManagementService.Stub {
  public NetworkManagementService() {
    super(LocalPermissionEnforcer.INSTANCE);
  }

  public boolean isBandwidthControlEnabled() {
    return false;
  }

  public boolean isFirewallEnabled() {
    return false;
  }

  public String[] listInterfaces() {
    return new String[] {"lo"};
  }

  /** setUidCleartextNetworkPolicy: kept by netd's firewall; nothing enforces it here. */
  public void setUidCleartextNetworkPolicy(int uid, int policy) {}

}
