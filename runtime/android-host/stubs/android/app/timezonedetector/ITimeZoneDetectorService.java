package android.app.timezonedetector;

import android.app.time.ITimeZoneDetectorListener;
import android.app.time.TimeZoneCapabilitiesAndConfig;
import android.app.time.TimeZoneConfiguration;
import android.app.time.TimeZoneState;

public interface ITimeZoneDetectorService {
  TimeZoneCapabilitiesAndConfig getCapabilitiesAndConfig();

  void addListener(ITimeZoneDetectorListener listener);

  void removeListener(ITimeZoneDetectorListener listener);

  boolean updateConfiguration(TimeZoneConfiguration configuration);

  TimeZoneState getTimeZoneState();

  boolean confirmTimeZone(String timeZoneId);

  boolean setManualTimeZone(ManualTimeZoneSuggestion timeZoneSuggestion);

  boolean suggestManualTimeZone(ManualTimeZoneSuggestion timeZoneSuggestion);

  void suggestTelephonyTimeZone(TelephonyTimeZoneSuggestion timeZoneSuggestion);

  String getHomeTimeZone();

  abstract class Stub extends android.os.Binder implements ITimeZoneDetectorService {
    public Stub() {}
  }
}
