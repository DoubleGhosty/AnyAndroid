package aa.host.services;

import android.content.ComponentName;
import android.media.session.IActiveSessionsListener;
import android.media.session.ISessionManager;
import android.os.Binder;

/**
 * The "media_session" service (MediaSessionService of Android 17) of a device where no media
 * session is active: nothing plays. Listeners of active sessions are verified and kept as AOSP
 * keeps them (verifySessionsRequest, then enforceMediaPermissions); the list is empty and never
 * changes, so they are never called.
 *
 * Not done: sessions themselves (createSession), media keys, volume routing.
 */
public final class MediaSessionService extends ISessionManager.Stub {
  private final PackageService packages;
  private final java.util.List<IActiveSessionsListener> listeners = new java.util.ArrayList<>();

  public MediaSessionService(PackageService packages) {
    this.packages = packages;
  }

  /**
   * verifySessionsRequest and enforceMediaPermissions: a component must belong to the calling uid,
   * and the caller must hold MEDIA_CONTENT_CONTROL (or be the system).
   */
  private void verifySessionsRequest(ComponentName componentName) {
    int uid = Binder.getCallingUid();
    if (componentName != null) {
      String[] own = packages.getPackagesForUid(uid);
      boolean ok = false;
      if (own != null) for (String p : own) ok |= p.equals(componentName.getPackageName());
      if (!ok) {
        throw new SecurityException("Package " + componentName.getPackageName() + " does not belong to " + uid);
      }
    }
    if (uid == 0 || uid == 1000) return;
    if (packages.checkUidPermission("android.permission.MEDIA_CONTENT_CONTROL", uid) != 0) {
      throw new SecurityException("Missing permission to control media.");
    }
  }

  public java.util.List getSessions(ComponentName componentName, int userId, String callingPackage) {
    verifySessionsRequest(componentName);
    return new java.util.ArrayList<>();
  }

  public void addSessionsListener(IActiveSessionsListener listener, ComponentName componentName, int userId,
      String callingPackage) {
    verifySessionsRequest(componentName);
    synchronized (listeners) {
      listeners.add(listener);
    }
  }

  public void removeSessionsListener(IActiveSessionsListener listener) {
    synchronized (listeners) {
      listeners.remove(listener);
    }
  }
}
