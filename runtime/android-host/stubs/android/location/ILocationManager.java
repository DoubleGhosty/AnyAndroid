package android.location;

import android.app.PendingIntent;
import android.location.provider.ForwardGeocodeRequest;
import android.location.provider.IGeocodeCallback;
import android.location.provider.IProviderRequestListener;
import android.location.provider.ProviderProperties;
import android.location.provider.ReverseGeocodeRequest;
import android.os.Bundle;
import android.os.ICancellationSignal;
import java.util.List;

// Declaration of the framework class for javac only (see runtime/android-host/README.md).
public interface ILocationManager {
  abstract class Stub extends android.os.Binder implements ILocationManager {
    public Stub(android.os.PermissionEnforcer enforcer) {}
  }

  void addGnssAntennaInfoListener(IGnssAntennaInfoListener listener, String packageName, String attributionTag,
      String listenerId);

  void addGnssMeasurementsListener(GnssMeasurementRequest request, IGnssMeasurementsListener listener, String
      packageName, String attributionTag, String listenerId);

  void addGnssNavigationMessageListener(IGnssNavigationMessageListener listener, String packageName, String
      attributionTag, String listenerId);

  void addProviderRequestListener(IProviderRequestListener listener);

  void addTestProvider(String name, ProviderProperties properties, List<String> locationTags, String packageName,
      String attributionTag);

  void forwardGeocode(ForwardGeocodeRequest request, IGeocodeCallback callback);

  List<String> getAllProviders();

  String[] getBackgroundThrottlingWhitelist();

  String getBestProvider(Criteria criteria, boolean enabledOnly);

  ICancellationSignal getCurrentLocation(String provider, LocationRequest request, ILocationCallback callback, String
      packageName, String attributionTag, String listenerId);

  String getExtraLocationControllerPackage();

  List getGnssAntennaInfos();

  int getGnssBatchSize();

  GnssCapabilities getGnssCapabilities();

  String getGnssHardwareModelName();

  int getGnssYearOfHardware();

  Location getLastLocation(String provider, LastLocationRequest request, String packageName, String attributionTag);

  List<String> getProviderPackages(String provider);

  ProviderProperties getProviderProperties(String provider);

  List<String> getProviders(Criteria criteria, boolean enabledOnly);

  boolean hasProvider(String provider);

  void injectLocation(Location location);

  boolean isAdasGnssLocationEnabledForUser(int userId);

  boolean isExtraLocationControllerPackageEnabled();

  boolean isGeocodeAvailable();

  boolean isLocationEnabledForUser(int userId);

  boolean isProviderEnabledForUser(String provider, int userId);

  boolean isProviderPackage(String provider, String packageName, String attributionTag);

  void registerGnssNmeaCallback(IGnssNmeaListener callback, String packageName, String attributionTag, String
      listenerId);

  void registerGnssStatusCallback(IGnssStatusListener callback, String packageName, String attributionTag, String
      listenerId);

  void registerLocationListener(String provider, LocationRequest request, ILocationListener listener, String
      packageName, String attributionTag, String listenerId);

  void registerLocationPendingIntent(String provider, LocationRequest request, PendingIntent pendingIntent, String
      packageName, String attributionTag);

  void removeGnssAntennaInfoListener(IGnssAntennaInfoListener listener);

  void removeGnssMeasurementsListener(IGnssMeasurementsListener listener);

  void removeGnssNavigationMessageListener(IGnssNavigationMessageListener listener);

  void removeProviderRequestListener(IProviderRequestListener listener);

  void removeTestProvider(String provider, String packageName, String attributionTag);

  void requestListenerFlush(String provider, ILocationListener listener, int requestCode);

  void requestPendingIntentFlush(String provider, PendingIntent pendingIntent, int requestCode);

  void reverseGeocode(ReverseGeocodeRequest request, IGeocodeCallback callback);

  void sendExtraCommand(String provider, String command, Bundle extras);

  void setExtraLocationControllerPackage(String packageName);

  void setExtraLocationControllerPackageEnabled(boolean enabled);

  void setLocationEnabledForUser(boolean enabled, int userId);

  void setTestProviderEnabled(String provider, boolean enabled, String packageName, String attributionTag);

  void setTestProviderLocation(String provider, Location location, String packageName, String attributionTag);

  void unregisterGnssNmeaCallback(IGnssNmeaListener callback);

  void unregisterGnssStatusCallback(IGnssStatusListener callback);

  void unregisterLocationListener(ILocationListener listener);

  void unregisterLocationPendingIntent(PendingIntent pendingIntent);
}
