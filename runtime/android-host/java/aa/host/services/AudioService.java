package aa.host.services;

import android.media.IAudioService;

/**
 * The "audio" service. What the framework asks when a view is clicked (View.playSoundEffect)
 * gets AudioService's answers, and the sound effects are not played. The players of the
 * process (PlayerBase: AudioTrack, MediaPlayer, SoundPool) register as with
 * PlaybackActivityMonitor: an id from AudioSystem.newAudioPlayerId, then their events (started,
 * paused, stopped) and attributes until they are released.
 */
public final class AudioService extends IAudioService.Stub {
  public AudioService() {
    super(LocalPermissionEnforcer.INSTANCE);
  }

  /** Set by SystemUI on a phone; false until then, as in AudioService. */
  @Override
  public boolean areNavigationRepeatSoundEffectsEnabled() {
    return false;
  }

  @Override
  public boolean isHomeSoundEffectEnabled() {
    return false;
  }

  /** AudioService.playSoundEffect: nothing to play the effect on. */
  @Override
  public void playSoundEffect(int effectType, int userId) {}

  @Override
  public void playSoundEffectVolume(int effectType, float volume) {}

  /** PlaybackActivityMonitor.trackPlayer: a new player interface id. */
  @Override
  public int trackPlayer(android.media.PlayerBase.PlayerIdCard pic) {
    int piid = (Integer) aa.host.Reflect.callStatic(aa.host.Reflect.type("android.media.AudioSystem"),
        "newAudioPlayerId");
    synchronized (players) {
      players.put(piid, PLAYER_STATE_IDLE);
    }
    return piid;
  }

  /** AudioPlaybackConfiguration.PLAYER_STATE_IDLE. */
  private static final int PLAYER_STATE_IDLE = 1;

  /** The registered players and their last state (PlaybackActivityMonitor.mPlayers). */
  private final java.util.Map<Integer, Integer> players = new java.util.HashMap<>();

  @Override
  public void playerAttributes(int piid, android.media.AudioAttributes attr) {}

  /** PlaybackActivityMonitor.playerEvent: the player's new state (started, paused, stopped...). */
  @Override
  public void playerEvent(int piid, int event, int[] eventValues) {
    synchronized (players) {
      if (players.containsKey(piid)) players.put(piid, event);
    }
  }

  @Override
  public void releasePlayer(int piid) {
    synchronized (players) {
      players.remove(piid);
    }
  }

  @Override
  public void playerSessionId(int piid, int sessionId) {}

  /** AudioManager.AUDIOFOCUS_REQUEST_GRANTED. */
  private static final int AUDIOFOCUS_REQUEST_GRANTED = 1;

  /**
   * MediaFocusControl.requestAudioFocus: granted, the process being the only one that asks
   * (no other focus owner to notify of a loss).
   */
  @Override
  public int requestAudioFocus(android.media.AudioAttributes aa, int durationHint, android.os.IBinder cb,
      android.media.IAudioFocusDispatcher fd, String clientId, String callingPackageName, String attributionTag,
      int flags, android.media.audiopolicy.IAudioPolicyCallback pcb, int sdk, android.os.IBinder token) {
    return AUDIOFOCUS_REQUEST_GRANTED;
  }

  @Override
  public int abandonAudioFocus(android.media.IAudioFocusDispatcher fd, String clientId,
      android.media.AudioAttributes aa, String callingPackageName, android.os.IBinder token) {
    return AUDIOFOCUS_REQUEST_GRANTED;
  }

  /** AudioService.MAX_STREAM_VOLUME and MIN_STREAM_VOLUME, by stream type (phone defaults). */
  private static final int[] MAX_STREAM_VOLUME = {5, 7, 7, 15, 7, 7, 15, 7, 15, 15, 15, 15};
  private static final int[] MIN_STREAM_VOLUME = {1, 0, 0, 0, 1, 0, 0, 0, 0, 0, 1, 0};

  private static int clampStream(int streamType) {
    if (streamType < 0 || streamType >= MAX_STREAM_VOLUME.length) {
      throw new IllegalArgumentException("Bad stream type " + streamType);
    }
    return streamType;
  }

  /** getMode: AudioManager.MODE_NORMAL, no call or communication in progress. */
  public int getMode() {
    return 0;
  }

  /** The stream's volume index: AudioSystem.DEFAULT_STREAM_VOLUME until a volume is set. */
  @Override
  public int getStreamVolume(int streamType) {
    int[] defaults = (int[]) aa.host.Reflect.getStatic(aa.host.Reflect.type("android.media.AudioSystem"),
        "DEFAULT_STREAM_VOLUME");
    return defaults[clampStream(streamType)];
  }

  @Override
  public int getStreamMaxVolume(int streamType) {
    return MAX_STREAM_VOLUME[clampStream(streamType)];
  }

  @Override
  public int getStreamMinVolume(int streamType) {
    return MIN_STREAM_VOLUME[clampStream(streamType)];
  }

  /** Registered by SystemUI on a phone: none here, Ringtone plays with a local player. */
  @Override
  public android.media.IRingtonePlayer getRingtonePlayer() {
    return null;
  }
}
