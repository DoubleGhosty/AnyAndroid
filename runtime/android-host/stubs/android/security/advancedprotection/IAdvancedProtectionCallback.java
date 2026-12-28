package android.security.advancedprotection;

// Declaration of the framework class for javac only (see runtime/android-host/README.md).
public interface IAdvancedProtectionCallback extends android.os.IInterface {
  void onAdvancedProtectionChanged(boolean enabled) throws android.os.RemoteException;
}
