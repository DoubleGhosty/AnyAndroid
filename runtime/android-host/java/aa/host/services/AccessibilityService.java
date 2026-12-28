package aa.host.services;

import aa.host.Reflect;
import android.content.pm.ParceledListSlice;
import android.content.pm.ResolveInfo;
import android.content.pm.ServiceInfo;
import android.content.res.Resources;
import android.os.Binder;
import android.view.accessibility.IAccessibilityManager;
import android.view.accessibility.IAccessibilityManagerClient;
import java.util.ArrayList;
import java.util.List;

/**
 * The "accessibility" service (AccessibilityManagerService, android-17.0.0_r1): the accessibility
 * services the packages declare are listed; none is ever enabled nor bound.
 */
public final class AccessibilityService extends IAccessibilityManager.Stub {
  private static final String SERVICE_INTERFACE = "android.accessibilityservice.AccessibilityService";
  /** ServiceInfo.FLAG_EXTERNAL_SERVICE. */
  private static final int FLAG_EXTERNAL_SERVICE = 0x4;

  private final PackageService packages;

  public AccessibilityService(PackageService packages) {
    super(LocalPermissionEnforcer.INSTANCE);
    this.packages = packages;
  }

  /** AccessibilitySecurityPolicy.resolveCallingUserIdEnforcingPermissionsLocked: true for user 0. */
  private boolean currentUser(int userId) {
    if (userId == 0 || userId == -2 || userId == -3) return true;  // USER_CURRENT, USER_CURRENT_OR_SELF
    int uid = Binder.getCallingUid();
    if (uid != 0 && uid != 1000 && packages.checkUidPermission("android.permission.INTERACT_ACROSS_USERS", uid) != 0
        && packages.checkUidPermission("android.permission.INTERACT_ACROSS_USERS_FULL", uid) != 0) {
      throw new SecurityException("Call from user 0 as user " + userId + " without permission INTERACT_ACROSS_USERS or "
          + "INTERACT_ACROSS_USERS_FULL not allowed.");
    }
    return false;
  }

  /**
   * parseAccessibilityServiceInfos: the services that answer the AccessibilityService action and
   * ask for BIND_ACCESSIBILITY_SERVICE (canRegisterService; its app op is allowed by default).
   * No other package is hidden from the caller, as in the rest of PackageService.
   */
  @Override
  public ParceledListSlice getInstalledAccessibilityServiceList(int userId) {
    List<Object> out = new ArrayList<>();
    if (!currentUser(userId)) return new ParceledListSlice<>(out);
    Object context = android.app.ActivityThread.currentSystemContext();
    for (ServiceInfo service : packages.servicesForAction(SERVICE_INTERFACE)) {
      if (!"android.permission.BIND_ACCESSIBILITY_SERVICE".equals(Reflect.get(service, "permission"))
          || ((Integer) Reflect.get(service, "flags") & FLAG_EXTERNAL_SERVICE) != 0) {
        System.err.println("W/AccessibilityManagerService: Skipping accessibility service " + service.packageName + "/"
            + service.name);
        continue;
      }
      ResolveInfo resolved = new ResolveInfo();
      resolved.serviceInfo = service;
      try {
        out.add(Reflect.newInstance(Reflect.type("android.accessibilityservice.AccessibilityServiceInfo"), resolved, context));
      } catch (RuntimeException e) {  // XmlPullParserException, IOException: the service is left out
        System.err.println("E/AccessibilityManagerService: Error while initializing AccessibilityServiceInfo: " + e.getCause());
      }
    }
    return new ParceledListSlice<>(out);
  }

  /** The bound services (mBoundServices): none. */
  @Override
  public List getEnabledAccessibilityServiceList(int feedbackType, int userId) {
    currentUser(userId);
    return new ArrayList<>();
  }

  /** The client's state (low half) and relevant event types (high half): none. */
  @Override
  public long addClient(IAccessibilityManagerClient client, int userId) {
    return 0L;
  }

  /** No user-set timeouts: interactive and non-interactive both 0 (an IntPair). */
  @Override
  public long getRecommendedTimeoutMillis() {
    return 0L;
  }

  /** AccessibilityUserState's default focus highlight, from the framework's resources. */
  @Override
  public int getFocusStrokeWidth() {
    Resources res = Resources.getSystem();
    return res.getDimensionPixelSize(res.getIdentifier("accessibility_focus_highlight_stroke_width", "dimen", "android"));
  }

  @Override
  public int getFocusColor() {
    Resources res = Resources.getSystem();
    return res.getColor(res.getIdentifier("accessibility_focus_highlight_color", "color", "android"));
  }
}
