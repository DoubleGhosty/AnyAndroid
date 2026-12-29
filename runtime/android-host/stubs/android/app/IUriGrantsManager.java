package android.app;

import android.content.UriPermission;
import android.content.pm.ParceledListSlice;
import android.net.Uri;
import android.os.IBinder;
import android.os.IInterface;
import android.os.RemoteException;

// Declarations of framework classes for javac only (see runtime/android-host/README.md).
public interface IUriGrantsManager extends IInterface {
  abstract class Stub extends android.os.Binder implements IUriGrantsManager {
    public Stub() {}

    @Override
    public IBinder asBinder() {
      throw new RuntimeException("stub");
    }
  }

  void takePersistableUriPermission(Uri uri, int modeFlags, String toPackage, int userId) throws RemoteException;

  void releasePersistableUriPermission(Uri uri, int modeFlags, String toPackage, int userId) throws RemoteException;

  void grantUriPermissionFromOwner(IBinder owner, int fromUid, String targetPkg, Uri uri, int mode, int sourceUserId,
      int targetUserId) throws RemoteException;

  ParceledListSlice<GrantedUriPermission> getGrantedUriPermissions(String packageName, int userId) throws RemoteException;

  void clearGrantedUriPermissions(String packageName, int userId) throws RemoteException;

  ParceledListSlice<UriPermission> getUriPermissions(String packageName, boolean incoming, boolean persistedOnly)
      throws RemoteException;

  int checkGrantUriPermission_ignoreNonSystem(int sourceUid, String targetPkg, Uri uri, int modeFlags, int userId)
      throws RemoteException;
}
