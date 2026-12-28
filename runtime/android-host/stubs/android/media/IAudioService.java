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
  int trackRecorder(android.os.IBinder recorder);
  void recorderEvent(int riid, int event);
  void releaseRecorder(int riid);
  void registerRecordingCallback(IRecordingConfigDispatcher rcdb);
  void unregisterRecordingCallback(IRecordingConfigDispatcher rcdb);
  boolean isMicrophoneMuted();
  void setMicrophoneMute(boolean on, String callingPackage, int userId, String attributionTag);
  void setMicrophoneMuteFromSwitch(boolean on);
  boolean isBluetoothA2dpOn();
  int getMode();
  void setMode(int mode, android.os.IBinder cb, String callingPackage);
  void registerModeDispatcher(IAudioModeDispatcher dispatcher);
  void unregisterModeDispatcher(IAudioModeDispatcher dispatcher);
  boolean isCallScreeningModeSupported();
  boolean isSpeakerphoneOn();
  void setSpeakerphoneOn(android.os.IBinder cb, boolean on, android.content.AttributionSource attributionSource);
  boolean isBluetoothScoOn();
  void setBluetoothScoOn(boolean on);
  void setRingerModeExternal(int ringerMode, String caller);
  void setRingerModeInternal(int ringerMode, String caller);
  int getVibrateSetting(int vibrateType);
  void setVibrateSetting(int vibrateType, int vibrateSetting);
  boolean shouldVibrate(int vibrateType);
  void setStreamVolume(int streamType, int index, int flags, String callingPackage);
  void setStreamVolumeWithAttribution(int streamType, int index, int flags, String callingPackage, String attributionTag);
  void setStreamVolumeForUid(int streamType, int index, int flags, String packageName, int uid, int pid,
      android.os.UserHandle userHandle, int targetSdkVersion);
  void adjustStreamVolume(int streamType, int direction, int flags, String callingPackage);
  void adjustStreamVolumeWithAttribution(int streamType, int direction, int flags, String callingPackage, String attributionTag);
  void adjustStreamVolumeForUid(int streamType, int direction, int flags, String packageName, int uid, int pid,
      android.os.UserHandle userHandle, int targetSdkVersion);
  void adjustVolume(int direction, int flags);
  void adjustSuggestedStreamVolume(int direction, int suggestedStreamType, int flags);
  void adjustSuggestedStreamVolumeForUid(int streamType, int direction, int flags, String packageName, int uid, int pid,
      android.os.UserHandle userHandle, int targetSdkVersion);
  void handleVolumeKey(android.view.KeyEvent event, boolean isOnTv, String callingPackage, String caller);
  int getLastAudibleStreamVolume(int streamType);
  boolean isStreamMute(int streamType);
  boolean isStreamAffectedByMute(int streamType);
  boolean isStreamMutableByUi(int streamType);
  boolean isStreamAffectedByRingerMode(int streamType);
  int getStreamTypeAlias(int streamType);
  int getUiSoundsStreamType();
  boolean isVolumeControlUsingVolumeGroups();
  boolean isMasterMute();
  int getVolumeGroupIdForAttributes(AudioAttributes attributes, int zoneId);
  java.util.List<android.media.audiopolicy.AudioVolumeGroup> getAudioVolumeGroups();
  java.util.List<android.media.audiopolicy.AudioProductStrategy> getAudioProductStrategies(boolean filterInternal);
  void setVolumeGroupVolumeIndex(int groupId, int index, int flags, String callingPackage, String attributionTag);
  int getVolumeGroupVolumeIndex(int groupId);
  int getVolumeGroupMaxVolumeIndex(int groupId);
  int getVolumeGroupMinVolumeIndex(int groupId);
  int getLastAudibleVolumeForVolumeGroup(int groupId);
  boolean isVolumeGroupMuted(int groupId);
  void adjustVolumeGroupVolume(int groupId, int direction, int flags, String callingPackage);
  int getSpatializerImmersiveAudioLevel();
  boolean isSpatializerEnabled();
  boolean isSpatializerAvailable();
  boolean isSpatializerAvailableForDevice(AudioDeviceAttributes device);
  boolean hasHeadTracker(AudioDeviceAttributes device);
  boolean isHeadTrackerAvailable();
  boolean canBeSpatialized(AudioAttributes attributes, AudioFormat format);
  java.util.List getSpatializedChannelMasks();
  void registerSpatializerCallback(ISpatializerCallback cb);
  void unregisterSpatializerCallback(ISpatializerCallback cb);
  void registerSpatializerHeadTrackerAvailableCallback(ISpatializerHeadTrackerAvailableCallback cb, boolean register);
  void registerLoudnessCodecUpdatesDispatcher(ILoudnessCodecUpdatesDispatcher dispatcher);
  void unregisterLoudnessCodecUpdatesDispatcher(ILoudnessCodecUpdatesDispatcher dispatcher);
  void startLoudnessCodecUpdates(int sessionId);
  void stopLoudnessCodecUpdates(int sessionId);
  void addLoudnessCodecInfo(int sessionId, int mediaCodecHash, LoudnessCodecInfo codecInfo);
  void removeLoudnessCodecInfo(int sessionId, LoudnessCodecInfo codecInfo);
  android.os.PersistableBundle getLoudnessParams(LoudnessCodecInfo codecInfo);
  AudioRoutesInfo startWatchingRoutes(IAudioRoutesObserver observer);
}
