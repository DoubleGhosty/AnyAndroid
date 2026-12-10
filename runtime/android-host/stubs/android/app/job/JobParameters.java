package android.app.job;

public class JobParameters {
  public JobParameters(android.os.IBinder callback, String namespace, int jobId, android.os.PersistableBundle extras,
      android.os.Bundle transientExtras, android.content.ClipData clipData, int clipGrantFlags,
      boolean overrideDeadlineExpired, boolean isExpedited, boolean isUserInitiated,
      android.net.Uri[] triggeredContentUris, String[] triggeredContentAuthorities, android.net.Network network) {}

  public void setStopReason(int reason, int internalStopReason, String debugStopReason) {
    throw new RuntimeException("stub");
  }
}
