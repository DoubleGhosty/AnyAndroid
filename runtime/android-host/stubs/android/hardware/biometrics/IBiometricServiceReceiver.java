package android.hardware.biometrics;

public interface IBiometricServiceReceiver {
  void onAuthenticationSucceeded(int authenticationType) throws android.os.RemoteException;

  void onError(int modality, int error, int vendorCode) throws android.os.RemoteException;
}
