package android.content.pm;

// Declaration of the framework class for javac only (see runtime/android-host/README.md).
public interface IPackageInstallerSession {
  abstract class Stub extends android.os.Binder implements IPackageInstallerSession {
    public Stub() {}
  }

  DataLoaderParamsParcel getDataLoaderParams();
}
