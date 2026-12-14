package android.os;

public interface IThermalStatusListener extends IInterface {
  void onStatusChange(int status) throws RemoteException;
}
