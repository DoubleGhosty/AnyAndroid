package android.content.pm;

// Declaration of the framework class for javac only (see runtime/android-host/README.md).
public class PackageInstaller {
  public static class SessionParams {
    public int mode;
    public int installFlags;
    public String appPackageName;
    public long sizeBytes;
    public int installReason;
    public int originatingUid;
  }

  public static class SessionInfo {
    public int sessionId;
    public int userId;
    public String installerPackageName;
    public int installerUid;
    public String resolvedBaseCodePath;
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
