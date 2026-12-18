package aa.host.services;

import android.content.ComponentName;
import android.os.Binder;
import com.android.internal.statusbar.IStatusBarService;

/**
 * The "statusbar" service (StatusBarManagerService of Android 17) of a device without SystemUI:
 * no status bar, no quick settings panel to host tiles.
 *
 * Not done: everything SystemUI shows (icons, notifications shade, panels, tiles' hosting).
 */
public final class StatusBarService extends IStatusBarService.Stub {
  private final PackageService packages;

  public StatusBarService(PackageService packages) {
    super(LocalPermissionEnforcer.INSTANCE);
    this.packages = packages;
  }

  /**
   * requestTileServiceListeningState: the tile must belong to the caller (SecurityException
   * otherwise, as StatusBarManagerService checks the package of the calling uid); the request
   * then goes to SystemUI's tile host, which this device does not have: no effect.
   */
  public void requestTileServiceListeningState(ComponentName componentName, int userId) {
    int uid = Binder.getCallingUid();
    if (uid == 1000 || uid == 0) return;
    String[] own = packages.getPackagesForUid(uid);
    if (own != null) {
      for (String p : own) if (p.equals(componentName.getPackageName())) return;
    }
    throw new SecurityException("Component package " + componentName.getPackageName()
        + " does not match calling uid " + uid);
  }
}
