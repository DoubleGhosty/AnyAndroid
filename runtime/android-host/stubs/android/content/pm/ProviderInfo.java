package android.content.pm;

public final class ProviderInfo extends ComponentInfo {
  public String authority;
  public int initOrder;
  public boolean multiprocess;
  public String readPermission;
  public String writePermission;
  public PathPermission[] pathPermissions;
  public boolean grantUriPermissions;
  public boolean forceUriPermissions;
  public android.os.PatternMatcher[] uriPermissionPatterns;
}
