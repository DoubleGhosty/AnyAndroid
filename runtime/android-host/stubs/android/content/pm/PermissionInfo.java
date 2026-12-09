package android.content.pm;

public class PermissionInfo extends PackageItemInfo {
  public String group;
  public int requestRes;
  public int protectionLevel;
  public int descriptionRes;
  public int flags;

  public PermissionInfo() {}

  public PermissionInfo(PermissionInfo orig) {}

  public PermissionInfo(String backgroundPermission) {}

  public static int fixProtectionLevel(int level) {
    throw new RuntimeException("stub");
  }
}
