package android.location;

public interface ILocationManager {
  abstract class Stub extends android.os.Binder implements ILocationManager {
    public Stub(android.os.PermissionEnforcer enforcer) {}
  }

  void registerGnssStatusCallback(IGnssStatusListener callback, String packageName, String attributionTag,
      String listenerId);

  void unregisterGnssStatusCallback(IGnssStatusListener callback);

  void setExtraLocationControllerPackage(String packageName);

  String getExtraLocationControllerPackage();

  void setExtraLocationControllerPackageEnabled(boolean enabled);

  boolean isExtraLocationControllerPackageEnabled();
}
