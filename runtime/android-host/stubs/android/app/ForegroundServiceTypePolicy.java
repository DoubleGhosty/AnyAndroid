package android.app;

import android.content.Context;

public abstract class ForegroundServiceTypePolicy {
  public static ForegroundServiceTypePolicy getDefaultPolicy() {
    throw new RuntimeException();
  }

  public abstract ForegroundServiceTypePolicyInfo getForegroundServiceTypePolicyInfo(int type, int defaultToType);

  public static final class ForegroundServiceTypePolicyInfo {
    public void setCustomPermission(ForegroundServiceTypePermission customPermission) {}
  }

  public abstract static class ForegroundServiceTypePermission {
    public ForegroundServiceTypePermission(String name) {}

    public abstract int checkPermission(Context context, int callerUid, int callerPid, String packageName,
        boolean allowWhileInUse);
  }
}
