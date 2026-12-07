package android.app;

import java.util.List;

public final class NotificationChannelGroup {
  public NotificationChannelGroup clone() { throw new RuntimeException("stub"); }
  public String getId() { throw new RuntimeException("stub"); }
  public CharSequence getName() { throw new RuntimeException("stub"); }
  public boolean isBlocked() { throw new RuntimeException("stub"); }
  public void setBlocked(boolean blocked) {}
  public List<NotificationChannel> getChannels() { throw new RuntimeException("stub"); }
  public void setChannels(List<NotificationChannel> channels) {}
  public int getUserLockedFields() { throw new RuntimeException("stub"); }
  public void lockFields(int field) {}
  public void unlockFields(int field) {}
}
