package android.os;

public class Handler {
  public Handler(Looper looper) {}

  public void handleMessage(Message msg) {}

  public final Looper getLooper() {
    throw new RuntimeException("stub");
  }

  public final boolean post(Runnable r) {
    throw new RuntimeException("stub");
  }

  public final boolean postDelayed(Runnable r, long delayMillis) {
    throw new RuntimeException("stub");
  }

  public final void removeCallbacks(Runnable r) {
    throw new RuntimeException("stub");
  }
}
