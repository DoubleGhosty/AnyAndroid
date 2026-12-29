package android.os;

// Declaration of the framework class for javac only (see ../../../README.md).
public final class CancellationSignal {
  public CancellationSignal() {}

  public void cancel() {}

  public static ICancellationSignal createTransport() {
    throw new RuntimeException("stub");
  }

  public static CancellationSignal fromTransport(ICancellationSignal transport) {
    throw new RuntimeException("stub");
  }

  public void setOnCancelListener(OnCancelListener listener) {}

  public interface OnCancelListener {
    void onCancel();
  }
}
