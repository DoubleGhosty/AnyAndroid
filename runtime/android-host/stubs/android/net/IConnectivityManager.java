package android.net;

public interface IConnectivityManager {
  abstract class Stub extends android.os.Binder implements IConnectivityManager {
    public Stub() {}
  }

  void reportNetworkConnectivity(Network network, boolean hasConnectivity);
}
