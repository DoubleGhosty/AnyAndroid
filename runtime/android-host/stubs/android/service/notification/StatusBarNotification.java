package android.service.notification;

import android.app.Notification;
import android.os.UserHandle;

public class StatusBarNotification {
  public StatusBarNotification(String pkg, String opPkg, int id, String tag, int uid, int initialPid,
      Notification notification, UserHandle user, String overrideGroupKey, long postTime) {}

  public String getKey() {
    throw new RuntimeException("stub");
  }

  public String getPackageName() {
    throw new RuntimeException("stub");
  }

  public String getOpPkg() {
    throw new RuntimeException("stub");
  }

  public int getId() {
    throw new RuntimeException("stub");
  }

  public String getTag() {
    throw new RuntimeException("stub");
  }

  public int getUserId() {
    throw new RuntimeException("stub");
  }

  public Notification getNotification() {
    throw new RuntimeException("stub");
  }

  @Override
  public StatusBarNotification clone() {
    throw new RuntimeException("stub");
  }
}
