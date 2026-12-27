package android.net;

import android.os.CancellationSignal;
import java.util.concurrent.Executor;

// Declaration of the framework class for javac only (see ../../../README.md).
public final class DnsResolver {
  public static DnsResolver getInstance() {
    return null;
  }

  public void rawQuery(Network network, byte[] query, int flags, Executor executor, CancellationSignal cancellationSignal,
      Callback<? super byte[]> callback) {}

  public void rawQuery(Network network, String domain, int nsClass, int nsType, int flags, Executor executor,
      CancellationSignal cancellationSignal, Callback<? super byte[]> callback) {}

  public interface Callback<T> {
    void onAnswer(T answer, int rcode);

    void onError(DnsException error);
  }

  public static class DnsException extends Exception {
    public final int code;

    DnsException(int code, Throwable cause) {
      this.code = code;
    }
  }
}
