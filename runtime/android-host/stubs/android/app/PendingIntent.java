package android.app;

import android.content.IIntentSender;
import android.content.Intent;

public final class PendingIntent {
  public PendingIntent(IIntentSender target) {}

  public IIntentSender getTarget() {
    throw new RuntimeException("stub");
  }

  public static PendingIntent getActivityAsUser(android.content.Context context, int requestCode, Intent intent, int flags,
      android.os.Bundle options, android.os.UserHandle user) {
    throw new RuntimeException("stub");
  }

  public android.content.IntentSender getIntentSender() {
    throw new RuntimeException("stub");
  }

  public static boolean isNewMutableDisallowedImplicitPendingIntent(int flags, Intent intent, boolean isActivityResultType) {
    throw new RuntimeException("stub");
  }

  public boolean addCancelListener(java.util.concurrent.Executor executor, CancelListener cancelListener) {
    throw new RuntimeException("stub");
  }

  public void removeCancelListener(CancelListener cancelListener) {}

  public interface CancelListener {
    void onCanceled(PendingIntent intent);
  }

  public void send(android.content.Context context, int code, Intent intent) throws CanceledException {
    throw new RuntimeException("stub");
  }

  public static class CanceledException extends android.util.AndroidException {}
}
