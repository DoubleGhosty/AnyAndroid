package android.app;

import android.content.IIntentSender;
import android.content.Intent;

public final class PendingIntent {
  public PendingIntent(IIntentSender target) {}

  public IIntentSender getTarget() {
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
}
