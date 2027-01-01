package android.os;

public class RemoteCallbackList<E extends IInterface> {
  public RemoteCallbackList() {}

  public boolean register(E callback, Object cookie) {
    throw new RuntimeException("stub");
  }

  public boolean unregister(E callback) {
    throw new RuntimeException("stub");
  }

  public int getRegisteredCallbackCount() {
    throw new RuntimeException("stub");
  }

  public int beginBroadcast() {
    throw new RuntimeException("stub");
  }

  public E getBroadcastItem(int index) {
    throw new RuntimeException("stub");
  }

  public Object getBroadcastCookie(int index) {
    throw new RuntimeException("stub");
  }

  public void finishBroadcast() {}

  public void onCallbackDied(E callback, Object cookie) {
    throw new RuntimeException("stub");
  }
}
