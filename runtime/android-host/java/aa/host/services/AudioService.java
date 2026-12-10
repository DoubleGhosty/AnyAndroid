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
}
