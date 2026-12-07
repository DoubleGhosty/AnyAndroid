package android.app;

import android.net.Uri;

public final class NotificationChannel {
  public NotificationChannel(String id, CharSequence name, int importance) {}

  public NotificationChannel copy() { throw new RuntimeException("stub"); }
  public String getId() { throw new RuntimeException("stub"); }
  public CharSequence getName() { throw new RuntimeException("stub"); }
  public void setName(CharSequence name) {}
  public String getDescription() { throw new RuntimeException("stub"); }
  public void setDescription(String description) {}
  public String getGroup() { throw new RuntimeException("stub"); }
  public void setGroup(String groupId) {}
  public int getImportance() { throw new RuntimeException("stub"); }
  public void setImportance(int importance) {}
  public int getOriginalImportance() { throw new RuntimeException("stub"); }
  public void setOriginalImportance(int importance) {}
  public boolean isBlockable() { throw new RuntimeException("stub"); }
  public void setBlockable(boolean blockable) {}
  public boolean isDeleted() { throw new RuntimeException("stub"); }
  public void setDeleted(boolean deleted) {}
  public void setDeletedTimeMs(long time) {}
  public boolean isBundleChannel() { throw new RuntimeException("stub"); }
  public int getUserLockedFields() { throw new RuntimeException("stub"); }
  public void lockFields(int field) {}
  public void unlockFields(int field) {}
  public boolean canBypassDnd() { throw new RuntimeException("stub"); }
  public void setBypassDnd(boolean bypassDnd) {}
  public int getLockscreenVisibility() { throw new RuntimeException("stub"); }
  public void setLockscreenVisibility(int visibility) {}
  public void setAllowBubbles(int allowed) {}
  public void setImportantConversation(boolean important) {}
  public void setShowBadge(boolean showBadge) {}
  public void setImportanceLockedByCriticalDeviceFunction(boolean locked) {}
  public String getParentChannelId() { throw new RuntimeException("stub"); }
  public String getConversationId() { throw new RuntimeException("stub"); }
  public Uri getSound() { throw new RuntimeException("stub"); }
}
