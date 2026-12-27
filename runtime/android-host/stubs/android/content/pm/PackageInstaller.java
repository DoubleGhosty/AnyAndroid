package android.content.pm;

// Declaration of the framework class for javac only (see runtime/android-host/README.md).
public class PackageInstaller {
  public abstract static class SessionCallback {
    public abstract void onCreated(int sessionId);
    public abstract void onBadgingChanged(int sessionId);
    public abstract void onActiveChanged(int sessionId, boolean active);
    public abstract void onProgressChanged(int sessionId, float progress);
    public abstract void onFinished(int sessionId, boolean success);
  }

  public static class SessionParams {
    public android.graphics.Bitmap appIcon;
    public String appLabel;
    public int mode;
    public int installFlags;
    public String appPackageName;
    public long sizeBytes;
    public int installReason;
    public int originatingUid;
  }

  public static class SessionInfo {
    public android.graphics.Bitmap appIcon;
    public CharSequence appLabel;
    public int sessionId;
    public int userId;
    public String installerPackageName;
    public int installerUid;
    public float progress;
    public boolean sealed;
    public boolean active;
    public int mode;
    public int installReason;
    public int installFlags;
    public long sizeBytes;
    public String appPackageName;
    public int originatingUid;
    public boolean isCommitted;
    public long createdMillis;
    public long updatedMillis;
    public int parentSessionId;

    public SessionInfo() {}
  }
}
