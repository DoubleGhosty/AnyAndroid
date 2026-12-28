package android.app.role;

import android.os.Binder;
import android.os.IBinder;
import android.os.IInterface;

// Only the methods AnyAndroid implements (the others answer neutral values).
public interface IRoleManager extends IInterface {
  abstract class Stub extends Binder implements IRoleManager {
    public Stub() {}

    @Override
    public IBinder asBinder() {
      return this;
    }
  }

  void addOnRoleHoldersChangedListenerAsUser(IOnRoleHoldersChangedListener listener, int userId);

  void removeOnRoleHoldersChangedListenerAsUser(IOnRoleHoldersChangedListener listener, int userId);

  String getBrowserRoleHolder(int userId);
}
