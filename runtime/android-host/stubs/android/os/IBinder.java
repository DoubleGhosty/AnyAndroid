package android.os;

// Declarations of framework classes for javac only (see runtime/android-host/README.md).
public interface IBinder {
  IInterface queryLocalInterface(String descriptor);
  boolean transact(int code, Parcel data, Parcel reply, int flags) throws RemoteException;
  void linkToDeath(DeathRecipient recipient, int flags) throws RemoteException;
  boolean unlinkToDeath(DeathRecipient recipient, int flags);
  boolean isBinderAlive();
  boolean pingBinder();

  interface DeathRecipient {
    void binderDied();
  }
}
