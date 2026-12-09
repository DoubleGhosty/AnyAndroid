package com.android.internal.app;

public interface IAppOpsService {
  abstract class Stub extends android.os.Binder implements IAppOpsService {
    public Stub(android.os.PermissionEnforcer enforcer) {}
  }
}
