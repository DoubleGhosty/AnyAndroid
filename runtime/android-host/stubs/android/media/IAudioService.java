package android.media;

import android.os.Binder;

public interface IAudioService {
  abstract class Stub extends Binder implements IAudioService {
    public Stub(android.os.PermissionEnforcer enforcer) {}

    public static IAudioService asInterface(android.os.IBinder obj) {
      throw new RuntimeException("stub");
    }
  }

  boolean areNavigationRepeatSoundEffectsEnabled();
  boolean isHomeSoundEffectEnabled();
  void playSoundEffect(int effectType, int userId);
  void playSoundEffectVolume(int effectType, float volume);
  int trackPlayer(PlayerBase.PlayerIdCard pic);
  void playerAttributes(int piid, AudioAttributes attr);
  void playerEvent(int piid, int event, int[] eventValues);
  void releasePlayer(int piid);
  void playerSessionId(int piid, int sessionId);
  int requestAudioFocus(AudioAttributes aa, int durationHint, android.os.IBinder cb, IAudioFocusDispatcher fd,
      String clientId, String callingPackageName, String attributionTag, int flags,
      android.media.audiopolicy.IAudioPolicyCallback pcb, int sdk, android.os.IBinder token);
  int abandonAudioFocus(IAudioFocusDispatcher fd, String clientId, AudioAttributes aa, String callingPackageName,
      android.os.IBinder token);
  int getStreamVolume(int streamType);
  int getStreamMaxVolume(int streamType);
  int getStreamMinVolume(int streamType);
  IRingtonePlayer getRingtonePlayer();
  boolean isVolumeFixed();
  int getRingerModeExternal();
  int getRingerModeInternal();
  boolean isValidRingerMode(int ringerMode);
  boolean isAudioServerRunning();
  boolean isMusicActive(boolean remotely);
  java.util.List<AudioDeviceAttributes> getDevicesForAttributes(AudioAttributes attributes);
  java.util.List<AudioDeviceAttributes> getDevicesForAttributesUnprotected(AudioAttributes attributes);
  java.util.List<AudioDeviceAttributes> getAvailableCommunicationDevices();
  java.util.List<AudioPlaybackConfiguration> getActivePlaybackConfigurations();
  void registerPlaybackCallback(IPlaybackConfigDispatcher pcdb);
  void unregisterPlaybackCallback(IPlaybackConfigDispatcher pcdb);
  java.util.List getActiveRecordingConfigurations();
  boolean isBluetoothA2dpOn();
  AudioRoutesInfo startWatchingRoutes(IAudioRoutesObserver observer);
}
