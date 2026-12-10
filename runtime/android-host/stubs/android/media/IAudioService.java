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
}
