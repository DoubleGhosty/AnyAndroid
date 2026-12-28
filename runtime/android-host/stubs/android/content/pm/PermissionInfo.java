package android.content.pm;

public class PermissionInfo extends PackageItemInfo {
  public final String backgroundPermission;
  public String group;
  public int requestRes;
  public int protectionLevel;
  public int descriptionRes;
  public int flags;

  public PermissionInfo() {
    throw new RuntimeException("stub");
  }

  public PermissionInfo(PermissionInfo orig) {
    throw new RuntimeException("stub");
  }

  public PermissionInfo(String backgroundPermission) {
    throw new RuntimeException("stub");
  }

  public static int fixProtectionLevel(int level) {
    throw new RuntimeException("stub");
  }
}
