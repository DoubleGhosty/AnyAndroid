package aa.host.services;

import android.content.pm.IPackageInstaller;
import android.content.pm.IPackageInstallerCallback;
import android.content.pm.ParceledListSlice;

/**
 * PackageManager.getPackageInstaller's service (PackageInstallerService of Android 17) on a device
 * where nothing is being installed: no session, staged or not, for any installer; callbacks are
 * accepted and never called.
 *
 * Not done: sessions (createSession, openSession, commit), uninstall, archiving.
 */
public final class PackageInstallerService extends IPackageInstaller.Stub {
  public PackageInstallerService() {
    super(LocalPermissionEnforcer.INSTANCE);
  }

  public ParceledListSlice getAllSessions(int userId) {
    return new ParceledListSlice<>(new java.util.ArrayList<>());
  }

  public ParceledListSlice getMySessions(String installerPackageName, int userId) {
    return new ParceledListSlice<>(new java.util.ArrayList<>());
  }

  public ParceledListSlice getStagedSessions() {
    return new ParceledListSlice<>(new java.util.ArrayList<>());
  }

  public void registerCallback(IPackageInstallerCallback callback, int userId) {}

  public void unregisterCallback(IPackageInstallerCallback callback) {}
}
