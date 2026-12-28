package aa.host.services;

import android.content.ComponentName;
import android.content.pm.ParceledListSlice;
import java.util.ArrayList;

/**
 * The "appwidget" service (AppWidgetServiceImpl) of a device without a home screen: no widget
 * host, so no widget is placed (no ids for any provider, no installed provider offered to a
 * host); updates reach no widget.
 */
public final class AppWidgetService extends com.android.internal.appwidget.IAppWidgetService.Stub {
  private final PackageService packages;

  public AppWidgetService(PackageService packages) {
    this.packages = packages;
  }

  public int[] getAppWidgetIds(ComponentName providerComponent) {
    return new int[0];
  }

  public int[] getAppWidgetIdsForHost(String callingPackage, int hostId) {
    return new int[0];
  }

  public ParceledListSlice getInstalledProvidersForProfile(int categoryFilter, int profileId, String packageName) {
    return new ParceledListSlice<>(new ArrayList<>());
  }

  public void updateAppWidgetProvider(ComponentName provider, android.widget.RemoteViews views) {}

  public boolean isBoundWidgetPackage(String packageName, int userId) {
    return false;
  }

  public boolean isRequestPinAppWidgetSupported(String packageName) {
    return false;
  }

  public int getMaxBitmapMemory() {
    return 1080 * 1920 * 4 * 6;  // AppWidgetServiceImpl: 6 screens of ARGB_8888
  }

  /**
   * notifyProviderInheritance: the providers written on AppWidgetProvider. The names must be the
   * caller's (SecurityPolicy.enforceCallFromPackage); no provider is known to the service, and
   * AppWidgetServiceImpl ignores the unknown ones.
   */
  @Override
  public void notifyProviderInheritance(ComponentName[] componentNames) {
    if (componentNames == null) return;
    int uid = android.os.Binder.getCallingUid();
    for (ComponentName name : componentNames) {
      if (name == null) return;
      if (uid != 0 && uid != 1000 && packages.getPackageUid(name.getPackageName(), 0, 0) != uid) {
        throw new SecurityException("Package " + name.getPackageName() + " does not belong to " + uid);  // checkPackage
      }
    }
  }
}
