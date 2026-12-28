package android.content.pm;

public class PathPermission extends android.os.PatternMatcher {
  public PathPermission(String pattern, int type, String readPermission, String writePermission) {
    super(pattern, type);
  }

  public String getReadPermission() {
    throw new RuntimeException("stub");
  }

  public String getWritePermission() {
    throw new RuntimeException("stub");
  }
}
