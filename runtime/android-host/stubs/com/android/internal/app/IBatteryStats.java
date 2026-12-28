package com.android.internal.app;

public interface IBatteryStats {
  abstract class Stub extends android.os.Binder implements IBatteryStats {
    public Stub(android.os.PermissionEnforcer enforcer) {}
  }

  void takeUidSnapshotsAsync(int[] uid, android.os.ResultReceiver result);
}
