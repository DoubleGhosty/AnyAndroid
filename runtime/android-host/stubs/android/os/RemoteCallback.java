package android.os;

public final class RemoteCallback {
  public interface OnResultListener {
    void onResult(Bundle result);
  }

  public RemoteCallback(OnResultListener listener) {}

  public void sendResult(Bundle result) {}
}
