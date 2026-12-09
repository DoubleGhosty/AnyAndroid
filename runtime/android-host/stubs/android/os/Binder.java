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

  @Override
  public IInterface queryLocalInterface(String descriptor) {
    return null;
  }
}
