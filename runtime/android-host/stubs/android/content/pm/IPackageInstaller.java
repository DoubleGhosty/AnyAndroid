package android.content.pm;

public interface IPackageInstaller {
  abstract class Stub extends android.os.Binder implements IPackageInstaller {
    public Stub(android.os.PermissionEnforcer enforcer) {}
  }
}
