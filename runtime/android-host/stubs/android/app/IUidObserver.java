package android.app;

import android.os.IInterface;
import android.os.RemoteException;

// Declarations of framework classes for javac only (see runtime/android-host/README.md).
public interface IUidObserver extends IInterface {
  abstract class Stub extends android.os.Binder implements IUidObserver {
    public Stub() {}

    @Override
    public android.os.IBinder asBinder() {
      throw new RuntimeException("stub");
    }
  }

  void onUidGone(int uid, boolean disabled) throws RemoteException;

  void onUidActive(int uid) throws RemoteException;

  void onUidIdle(int uid, boolean disabled) throws RemoteException;

  void onUidCachedChanged(int uid, boolean cached) throws RemoteException;

  void onUidProcAdjChanged(int uid, int adj) throws RemoteException;

  void onUidStateChanged(int uid, int procState, long procStateSeq, int capability) throws RemoteException;
}
