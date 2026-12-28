package android.os;

public class Binder implements IBinder {
  public Binder() {}

  public Binder(String descriptor) {}
  public static int getCallingUid() {
    throw new RuntimeException("stub");
  }

  public static int getCallingPid() {
    throw new RuntimeException("stub");
  }

  public void attachInterface(IInterface owner, String descriptor) {}
  public static long clearCallingIdentity() {
    throw new RuntimeException("stub");
  }
  public static void restoreCallingIdentity(long token) {
    throw new RuntimeException("stub");
  }
  public String getInterfaceDescriptor() {
    throw new RuntimeException("stub");
  }
  public final boolean transact(int code, Parcel data, Parcel reply, int flags) throws RemoteException {
    throw new RuntimeException("stub");
  }
  protected boolean onTransact(int code, Parcel data, Parcel reply, int flags) throws RemoteException {
    throw new RuntimeException("stub");
  }

  public void linkToDeath(DeathRecipient recipient, int flags) {
    throw new RuntimeException("stub");
  }

  public boolean unlinkToDeath(DeathRecipient recipient, int flags) {
    throw new RuntimeException("stub");
  }

  @Override
  public IInterface queryLocalInterface(String descriptor) {
    return null;
  }

  public boolean pingBinder() {
    throw new RuntimeException("stub");
  }

  public boolean isBinderAlive() {
    throw new RuntimeException("stub");
  }
}
