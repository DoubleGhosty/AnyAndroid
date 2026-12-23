package android.content.pm;

public class PermissionGroupInfo extends PackageItemInfo {
  public int descriptionRes;
  public int requestRes;
  public int flags;
  public int priority;

  public PermissionGroupInfo(int requestDetailResourceId, int backgroundRequestResourceId,
      int backgroundRequestDetailResourceId) {}

  public PermissionGroupInfo(PermissionGroupInfo orig) {}
}
