package android.os;

public final class Looper {
  public static void prepareMainLooper() {}

  public static Looper myLooper() {
    return null;
  }

  public static Looper getMainLooper() {
    return null;
  }

  public static void setObserver(Observer observer) {}

  public interface Observer {
    Object messageDispatchStarting();

    void messageDispatched(Object token, Message msg);

    void dispatchingThrewException(Object token, Message msg, Exception exception);
  }
}
