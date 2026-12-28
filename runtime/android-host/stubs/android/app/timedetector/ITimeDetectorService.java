package android.app.timedetector;

import android.app.time.ExternalTimeSuggestion;
import android.app.time.ITimeDetectorListener;
import android.app.time.TimeCapabilitiesAndConfig;
import android.app.time.TimeConfiguration;
import android.app.time.TimeState;
import android.app.time.UnixEpochTime;

public interface ITimeDetectorService {
  TimeCapabilitiesAndConfig getCapabilitiesAndConfig();

  void addListener(ITimeDetectorListener listener);

  void removeListener(ITimeDetectorListener listener);

  boolean updateConfiguration(TimeConfiguration timeConfiguration);

  TimeState getTimeState();

  boolean confirmTime(UnixEpochTime time);

  boolean setManualTime(ManualTimeSuggestion timeZoneSuggestion);

  void suggestExternalTime(ExternalTimeSuggestion timeSuggestion);

  boolean suggestManualTime(ManualTimeSuggestion timeSuggestion);

  void suggestTelephonyTime(TelephonyTimeSuggestion timeSuggestion);

  UnixEpochTime latestNetworkTime();

  abstract class Stub extends android.os.Binder implements ITimeDetectorService {
    public Stub() {}
  }
}
