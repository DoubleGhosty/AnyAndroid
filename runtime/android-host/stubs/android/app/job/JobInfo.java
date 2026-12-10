package android.app.job;

public class JobInfo {
  public static final int BACKOFF_POLICY_LINEAR = 0;
  public static final int BACKOFF_POLICY_EXPONENTIAL = 1;
  public static final long MAX_BACKOFF_DELAY_MILLIS = 5 * 60 * 60 * 1000;

  public static final long getMinPeriodMillis() {
    throw new RuntimeException("stub");
  }

  public static final long getMinFlexMillis() {
    throw new RuntimeException("stub");
  }

  public int getId() {
    throw new RuntimeException("stub");
  }

  public android.content.ComponentName getService() {
    throw new RuntimeException("stub");
  }

  public boolean isPersisted() {
    throw new RuntimeException("stub");
  }

  public boolean isPeriodic() {
    throw new RuntimeException("stub");
  }

  public long getIntervalMillis() {
    throw new RuntimeException("stub");
  }

  public long getFlexMillis() {
    throw new RuntimeException("stub");
  }

  public long getMinLatencyMillis() {
    throw new RuntimeException("stub");
  }

  public long getMaxExecutionDelayMillis() {
    throw new RuntimeException("stub");
  }

  public boolean hasEarlyConstraint() {
    throw new RuntimeException("stub");
  }

  public boolean hasLateConstraint() {
    throw new RuntimeException("stub");
  }

  public boolean isRequireCharging() {
    throw new RuntimeException("stub");
  }

  public boolean isRequireBatteryNotLow() {
    throw new RuntimeException("stub");
  }

  public boolean isRequireStorageNotLow() {
    throw new RuntimeException("stub");
  }

  public boolean isRequireDeviceIdle() {
    throw new RuntimeException("stub");
  }

  public android.net.NetworkRequest getRequiredNetwork() {
    throw new RuntimeException("stub");
  }

  public static final class TriggerContentUri {}

  public TriggerContentUri[] getTriggerContentUris() {
    throw new RuntimeException("stub");
  }

  public android.os.PersistableBundle getExtras() {
    throw new RuntimeException("stub");
  }

  public android.os.Bundle getTransientExtras() {
    throw new RuntimeException("stub");
  }

  public android.content.ClipData getClipData() {
    throw new RuntimeException("stub");
  }

  public int getClipGrantFlags() {
    throw new RuntimeException("stub");
  }

  public long getInitialBackoffMillis() {
    throw new RuntimeException("stub");
  }

  public int getBackoffPolicy() {
    throw new RuntimeException("stub");
  }

  public boolean isExpedited() {
    throw new RuntimeException("stub");
  }

  public boolean isUserInitiated() {
    throw new RuntimeException("stub");
  }
}
