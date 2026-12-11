package android.os;

public interface INetworkManagementService {
  abstract class Stub extends Binder implements INetworkManagementService {
    public Stub(PermissionEnforcer enforcer) {}
  }
}
