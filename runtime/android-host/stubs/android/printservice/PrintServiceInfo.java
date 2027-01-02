package android.printservice;

import android.content.ComponentName;
import android.content.Context;
import android.content.pm.ResolveInfo;

public final class PrintServiceInfo {
  public ComponentName getComponentName() {
    throw new RuntimeException("stub");
  }

  public void setIsEnabled(boolean isEnabled) {}

  public static PrintServiceInfo create(Context context, ResolveInfo resolveInfo) {
    throw new RuntimeException("stub");
  }
}
