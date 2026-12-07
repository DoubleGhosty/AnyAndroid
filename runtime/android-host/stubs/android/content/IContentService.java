package android.content;

import android.database.IContentObserver;
import android.net.Uri;
import android.os.Binder;

public interface IContentService {
  abstract class Stub extends Binder implements IContentService {
    public Stub(android.os.PermissionEnforcer enforcer) {}

    public static IContentService asInterface(android.os.IBinder obj) {
      throw new RuntimeException("stub");
    }
  }

  void registerContentObserver(Uri uri, boolean notifyForDescendants, IContentObserver observer, int userHandle,
      int targetSdkVersion);
  void unregisterContentObserver(IContentObserver observer);
  void notifyChange(Uri[] uris, IContentObserver observer, boolean observerWantsSelfNotifications, int flags,
      int userId, int targetSdkVersion, String callingPackage);
}
