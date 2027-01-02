package aa.host.services;

import aa.host.Reflect;
import android.content.Intent;
import android.net.Uri;
import android.os.Bundle;
import android.os.IRemoteCallback;
import android.os.RemoteCallbackList;
import android.os.RemoteException;
import java.util.ArrayList;
import java.util.List;

/**
 * PackageMonitorCallbackHelper (android-17.0.0_r1): who asked to hear of the packages by a callback in place of a broadcast, as
 * PackageMonitor does (the share sheet, which redoes its list). Of the actions, ACTION_PACKAGE_ADDED is the only one this
 * package manager ever has: nothing is uninstalled, and the changes of components are not told, here as by broadcast.
 */
final class PackageMonitorCallbacks {
  private static final String EXTRA_RESULT = "android.content.pm.extra.EXTRA_PACKAGE_MONITOR_CALLBACK_RESULT";
  private static final String EXTRA_USER_HANDLE = "android.intent.extra.user_handle";

  private final PackageService packages;
  /** The cookie is the uid that registered. */
  private final RemoteCallbackList<IRemoteCallback> callbacks = new RemoteCallbackList<>();

  PackageMonitorCallbacks(PackageService packages) {
    this.packages = packages;
  }

  void register(IRemoteCallback callback, int uid) {
    callbacks.register(callback, uid);
  }

  void unregister(IRemoteCallback callback) {
    callbacks.unregister(callback);
  }

  /** notifyPackageMonitor(ACTION_PACKAGE_ADDED): to those that see the package (broadcastAllowList). */
  void packageAdded(String packageName, Bundle extras) {
    Intent intent = new Intent("android.intent.action.PACKAGE_ADDED");
    Reflect.call(intent, "setData", Uri.parse("package:" + packageName));
    intent.putExtras(extras);
    intent.putExtra(EXTRA_USER_HANDLE, 0);
    Bundle result = new Bundle();
    Reflect.call(result, "putParcelable", EXTRA_RESULT, intent);
    List<IRemoteCallback> targets = new ArrayList<>();
    synchronized (callbacks) {
      for (int i = callbacks.beginBroadcast() - 1; i >= 0; i--) {
        if (packages.uidSees((Integer) callbacks.getBroadcastCookie(i), packageName)) targets.add(callbacks.getBroadcastItem(i));
      }
      callbacks.finishBroadcast();
    }
    for (IRemoteCallback callback : targets) {
      try {
        callback.sendResult(result);
      } catch (RemoteException e) {
        // Its process is gone.
      }
    }
  }
}
