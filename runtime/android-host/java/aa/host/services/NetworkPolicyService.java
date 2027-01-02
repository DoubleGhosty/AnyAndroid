package aa.host.services;

import android.net.INetworkPolicyManager;
import android.os.Binder;

/**
 * The "netpolicy" service (NetworkPolicyManagerService of Android 17) as far as the framework's
 * NetworkPolicyManager, ConnectivityManager.getRestrictBackgroundStatus and Settings' data saver
 * need it: the device-wide background data restriction (data saver, off at start) and the
 * policies of the applications' uids, which decide whether a uid may use metered networks in the
 * background. The one network here (Ethernet, unmetered) is never blocked by them. Permissions
 * as Android 17 enforces them: the AIDL's @EnforcePermission ("Access denied, requires: …") and
 * Context.enforceCallingOrSelfPermission with the tag "NetworkPolicy".
 *
 * <p>Not done: network policies with warning and limit bytes, subscription plans and overrides,
 * the listeners' callbacks and ACTION_RESTRICT_BACKGROUND_CHANGED, the foreground state of a uid
 * (which lifts its metered restrictions in AOSP), nothing persisted across launches.
 */
public final class NetworkPolicyService extends INetworkPolicyManager.Stub {
  /** NetworkPolicyManager.POLICY_NONE, POLICY_REJECT_METERED_BACKGROUND, POLICY_ALLOW_METERED_BACKGROUND. */
  private static final int POLICY_NONE = 0, POLICY_REJECT_METERED_BACKGROUND = 0x1, POLICY_ALLOW_METERED_BACKGROUND = 0x4;
  /** ConnectivityManager.RESTRICT_BACKGROUND_STATUS_DISABLED, _WHITELISTED, _ENABLED. */
  private static final int STATUS_DISABLED = 1, STATUS_WHITELISTED = 2, STATUS_ENABLED = 3;
  private static final String MANAGE = "android.permission.MANAGE_NETWORK_POLICY";
  private static final String OBSERVE = "android.permission.OBSERVE_NETWORK_POLICY";
  private static final String ACCESS_NETWORK_STATE = "android.permission.ACCESS_NETWORK_STATE";

  private final PackageService packages;
  private boolean restrictBackground;
  /** mUidPolicy: only uids with a policy other than POLICY_NONE. */
  private final java.util.Map<Integer, Integer> uidPolicies = new java.util.TreeMap<>();

  public NetworkPolicyService(PackageService packages) {
    super(LocalPermissionEnforcer.INSTANCE);
    this.packages = packages;
    packages.changes.onRemoval(r -> {  // ACTION_UID_REMOVED
      if (r.uidGone) putPolicy(r.uid, POLICY_NONE);
    });
  }

  private boolean holds(String permission) {
    int uid = Binder.getCallingUid();
    return uid == 0 || uid == 1000 || packages.checkUidPermission(permission, uid) == 0;
  }

  /** The stub's xxx_enforcePermission (PermissionEnforcer.enforcePermission). */
  private void enforcePermission(String permission) {
    if (!holds(permission)) throw new SecurityException("Access denied, requires: " + permission);
  }

  /** mContext.enforceCallingOrSelfPermission(permission, TAG), TAG = "NetworkPolicy". */
  private void enforceCallingOrSelf(String permission) {
    if (!holds(permission)) {
      throw new SecurityException("NetworkPolicy: Neither user " + Binder.getCallingUid()
          + " nor current process has " + permission + ".");
    }
  }

  /** UserHandle.isApp: policies only apply to applications' uids. */
  private static boolean isApp(int uid) {
    int appId = uid % 100000;
    return uid > 0 && appId >= 10000 && appId <= 19999;
  }

  private static void checkApp(int uid) {
    if (!isApp(uid)) throw new IllegalArgumentException("cannot apply policy to UID " + uid);
  }

  public synchronized boolean getRestrictBackground() {
    enforcePermission(MANAGE);
    return restrictBackground;
  }

  public synchronized void setRestrictBackground(boolean restrict) {
    enforceCallingOrSelf(MANAGE);
    restrictBackground = restrict;
  }

  public synchronized int getUidPolicy(int uid) {
    enforcePermission(MANAGE);
    return policyOf(uid);
  }

  private synchronized int policyOf(int uid) {
    return uidPolicies.getOrDefault(uid, POLICY_NONE);
  }

  private synchronized void putPolicy(int uid, int policy) {
    if (policy == POLICY_NONE) uidPolicies.remove(uid);
    else uidPolicies.put(uid, policy);
  }

  public synchronized void setUidPolicy(int uid, int policy) {
    enforcePermission(MANAGE);
    checkApp(uid);
    putPolicy(uid, policy);
  }

  public synchronized void addUidPolicy(int uid, int policy) {
    enforcePermission(MANAGE);
    checkApp(uid);
    putPolicy(uid, policyOf(uid) | policy);
  }

  public synchronized void removeUidPolicy(int uid, int policy) {
    enforcePermission(MANAGE);
    checkApp(uid);
    putPolicy(uid, policyOf(uid) & ~policy);
  }

  /** The uids whose policy has one of the bits given (POLICY_NONE: those without a policy, none kept). */
  public synchronized int[] getUidsWithPolicy(int policy) {
    enforcePermission(MANAGE);
    return uidPolicies.entrySet().stream()
        .filter(e -> (policy == POLICY_NONE && e.getValue() == policy) || (e.getValue() & policy) != 0)
        .mapToInt(java.util.Map.Entry::getKey).toArray();
  }

  /**
   * getRestrictBackgroundStatusInternal, also for ConnectivityService.getRestrictBackgroundStatusByCaller
   * (which asks with its own identity): a uid rejected from metered background data is restricted
   * even without data saver; with data saver, a uid allowed in the background is "whitelisted".
   */
  synchronized int restrictBackgroundStatus(int uid) {
    int policy = policyOf(uid);
    if (policy == POLICY_REJECT_METERED_BACKGROUND) return STATUS_ENABLED;
    if (!restrictBackground) return STATUS_DISABLED;
    return (policy & POLICY_ALLOW_METERED_BACKGROUND) != 0 ? STATUS_WHITELISTED : STATUS_ENABLED;
  }

  public int getRestrictBackgroundStatus(int uid) {
    enforceCallingOrSelf(OBSERVE);
    return restrictBackgroundStatus(uid);
  }

  public int getRestrictBackgroundByCaller() {
    enforcePermission(ACCESS_NETWORK_STATE);
    return restrictBackgroundStatus(Binder.getCallingUid());
  }

  /**
   * The metered reasons of the uid's blocked state: user restricted (POLICY_REJECT_METERED_BACKGROUND)
   * or data saver, lifted by the data saver allowlist; only applications' uids holding INTERNET
   * have any (isUidValidForDenylistRulesUL).
   */
  private synchronized boolean meteredBlocked(int uid) {
    if (!isApp(uid) || packages.checkUidPermission("android.permission.INTERNET", uid) != 0) return false;
    int policy = policyOf(uid);
    if ((policy & POLICY_REJECT_METERED_BACKGROUND) != 0) return true;
    return restrictBackground && (policy & POLICY_ALLOW_METERED_BACKGROUND) == 0;
  }

  public boolean isUidRestrictedOnMeteredNetworks(int uid) {
    enforcePermission(OBSERVE);
    return meteredBlocked(uid);
  }

  /** NetworkPolicyManager.isUidBlocked: only metered reasons exist here, so only metered networks. */
  public boolean isUidNetworkingBlocked(int uid, boolean meteredNetwork) {
    enforceCallingOrSelf(OBSERVE);
    return meteredNetwork && meteredBlocked(uid);
  }

  /** No network policy: no mobile network whose usage could be limited. */
  public android.net.NetworkPolicy[] getNetworkPolicies(String callingPackage) {
    enforcePermission(MANAGE);
    return new android.net.NetworkPolicy[0];
  }

  /** Listeners are accepted; no change is reported to them (see the class comment). */
  public void registerListener(android.net.INetworkPolicyListener listener) {}

  public void unregisterListener(android.net.INetworkPolicyListener listener) {}
}
