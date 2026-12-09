package com.android.internal.compat;

import android.content.pm.ApplicationInfo;
import android.os.Binder;

public interface IPlatformCompat {
  abstract class Stub extends Binder implements IPlatformCompat {
    public Stub(android.os.PermissionEnforcer enforcer) {}
  }

  boolean isChangeEnabled(long changeId, ApplicationInfo appInfo);

  boolean isChangeEnabledByPackageName(long changeId, String packageName, int userId);

  boolean isChangeEnabledByUid(long changeId, int uid);

  void reportChange(long changeId, ApplicationInfo appInfo);

  void reportChangeByPackageName(long changeId, String packageName, int userId);

  void reportChangeByUid(long changeId, int uid);
}
