package android.app;

import android.content.IIntentSender;
import android.content.Intent;

public final class PendingIntent {
  public PendingIntent(IIntentSender target) {}

  public static boolean isNewMutableDisallowedImplicitPendingIntent(int flags, Intent intent, boolean isActivityResultType) {
    throw new RuntimeException("stub");
  }
}
