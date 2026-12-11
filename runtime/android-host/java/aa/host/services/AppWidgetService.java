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
}
