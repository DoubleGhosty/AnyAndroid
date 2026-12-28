package android.content;

import android.os.IInterface;

public interface IContentProvider extends IInterface {
  int checkUriPermission(AttributionSource attributionSource, android.net.Uri uri, int uid, int modeFlags)
      throws android.os.RemoteException;
}
