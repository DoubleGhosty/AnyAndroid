package aa.host.services;

import aa.host.Reflect;
import android.media.AudioAttributes;
import android.media.AudioDeviceAttributes;
import android.media.AudioPlaybackConfiguration;
import android.media.IAudioService;
import android.media.IPlaybackConfigDispatcher;
import android.media.PlayerBase;
import android.os.Binder;
import android.os.IBinder;
import java.util.ArrayList;
import java.util.HashMap;
import java.util.List;
import java.util.Map;

/**
 * The "audio" service. What the framework asks when a view is clicked (View.playSoundEffect)
 * gets AudioService's answers, and the sound effects are not played. The players of the
 * process (PlayerBase: AudioTrack, MediaPlayer, SoundPool) register as with
 * PlaybackActivityMonitor: an id from AudioSystem.newAudioPlayerId, then their events (started,
 * paused, stopped) and attributes until they are released; AudioManager lists them and tells of
 * their changes.
 */
public final class AudioService extends IAudioService.Stub {
  private final PackageService packages;

  public AudioService(PackageService packages) {
    super(LocalPermissionEnforcer.INSTANCE);
    this.packages = packages;
    AudioPlaybackConfiguration.sPlayerDeathMonitor = this::forget;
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

  /** AudioPlaybackConfiguration.PLAYER_TYPE_JAM_SOUNDPOOL, PLAYER_STATE_RELEASED, PLAYER_UPDATE_PORT_ID. */
  private static final int PLAYER_TYPE_JAM_SOUNDPOOL = 3;
  private static final int PLAYER_STATE_RELEASED = 0;
  private static final int PLAYER_UPDATE_PORT_ID = 6;
  /** AudioSystem.STREAM_MUSIC. */
  private static final int STREAM_MUSIC = 3;

  /** The registered players (PlaybackActivityMonitor.mPlayers), and those told of their changes (mClients). */
  private final Map<Integer, AudioPlaybackConfiguration> players = new HashMap<>();
  private final Map<IBinder, PlaybackListener> listeners = new HashMap<>();

  /** PlaybackActivityMonitor.PlayMonitorClient; a privileged one sees every player, with its owner. */
  private static final class PlaybackListener {
    final IPlaybackConfigDispatcher callback;
    final boolean privileged;

    PlaybackListener(IPlaybackConfigDispatcher callback, boolean privileged) {
      this.callback = callback;
      this.privileged = privileged;
    }
  }

  /** PlaybackActivityMonitor.trackPlayer: a new player interface id. */
  @Override
  public int trackPlayer(PlayerBase.PlayerIdCard pic) {
    int piid = (Integer) Reflect.callStatic(Reflect.type("android.media.AudioSystem"), "newAudioPlayerId");
    AudioPlaybackConfiguration player =
        new AudioPlaybackConfiguration(pic, piid, Binder.getCallingUid(), Binder.getCallingPid());
    player.init();
    synchronized (players) {
      players.put(piid, player);
    }
    return piid;
  }

  /** The player, if it is the caller's (checkConfigurationCaller); null otherwise. Called with the lock. */
  private AudioPlaybackConfiguration callers(int piid) {
    AudioPlaybackConfiguration player = players.get(piid);
    int uid = Binder.getCallingUid();
    return player != null && (uid == 0 || uid == player.getClientUid()) ? player : null;
  }

  @Override
  public void playerAttributes(int piid, AudioAttributes attr) {
    boolean change;
    synchronized (players) {
      AudioPlaybackConfiguration player = callers(piid);
      change = player != null && player.handleAudioAttributesEvent(attr);
    }
    if (change) playbackChanged(false);
  }

  /** PlaybackActivityMonitor.playerEvent: the player's new state (started, paused, stopped...). */
  @Override
  public void playerEvent(int piid, int event, int[] eventValues) {
    if (event == PLAYER_UPDATE_PORT_ID) return;
    boolean change;
    synchronized (players) {
      AudioPlaybackConfiguration player = callers(piid);
      // SoundPool is not ready for state reporting, says AOSP: ignored until it is released.
      if (player == null || (player.getPlayerType() == PLAYER_TYPE_JAM_SOUNDPOOL && event != PLAYER_STATE_RELEASED)) {
        return;
      }
      change = player.handleStateEvent(event, eventValues);
    }
    if (change) playbackChanged(event == PLAYER_STATE_RELEASED);
  }

  @Override
  public void releasePlayer(int piid) {
    synchronized (players) {
      if (callers(piid) == null) return;
    }
    forget(piid);
  }

  /** A released player, or one whose process died (PlaybackActivityMonitor.playerDeath). */
  private void forget(int piid) {
    boolean change;
    synchronized (players) {
      AudioPlaybackConfiguration player = players.remove(piid);
      change = player != null && player.handleStateEvent(PLAYER_STATE_RELEASED, new int[0]);
    }
    if (change) playbackChanged(true);
  }

  @Override
  public void playerSessionId(int piid, int sessionId) {
    boolean change;
    synchronized (players) {
      AudioPlaybackConfiguration player = callers(piid);
      change = player != null && player.handleSessionIdEvent(sessionId);
    }
    if (change) playbackChanged(false);
  }

  private boolean granted(String permission) {
    int uid = Binder.getCallingUid();
    return uid == 0 || uid == 1000 || packages.checkUidPermission("android.permission." + permission, uid) == 0;
  }

  /** Every player, or anonymizeForPublicConsumption: the active ones, without what tells whose they are. */
  private List<AudioPlaybackConfiguration> configurations(boolean privileged) {
    synchronized (players) {
      List<AudioPlaybackConfiguration> out = new ArrayList<>();
      for (AudioPlaybackConfiguration p : players.values()) {
        if (privileged) {
          out.add(p);
        } else if (p.isActive()) {
          out.add(AudioPlaybackConfiguration.anonymizedCopy(p));
        }
      }
      return out;
    }
  }

  /** The media session service's, as system_server's own AudioPlaybackCallback: every player, at each change. */
  private java.util.function.Consumer<List<AudioPlaybackConfiguration>> monitor;

  void setPlayerMonitor(java.util.function.Consumer<List<AudioPlaybackConfiguration>> newMonitor) {
    monitor = newMonitor;
  }

  /** PlaybackActivityMonitor.dispatchPlaybackChange: each listener is told outside the locks. */
  private void playbackChanged(boolean released) {
    if (monitor != null) monitor.accept(configurations(true));
    List<PlaybackListener> to;
    synchronized (listeners) {
      if (listeners.isEmpty()) return;
      to = new ArrayList<>(listeners.values());
    }
    for (PlaybackListener l : to) {
      try {
        l.callback.dispatchPlaybackConfigChange(configurations(l.privileged), l.privileged && released);
      } catch (Exception e) {  // its process died
        System.err.println("W/AudioService: playback listener: " + e);
      }
    }
  }

  @Override
  public List<AudioPlaybackConfiguration> getActivePlaybackConfigurations() {
    return configurations(granted("MODIFY_AUDIO_ROUTING"));
  }

  @Override
  public void registerPlaybackCallback(IPlaybackConfigDispatcher pcdb) {
    if (pcdb == null) return;
    IBinder binder = pcdb.asBinder();
    synchronized (listeners) {
      listeners.put(binder, new PlaybackListener(pcdb, granted("MODIFY_AUDIO_ROUTING")));
    }
    try {
      binder.linkToDeath(() -> {
        synchronized (listeners) {
          listeners.remove(binder);
        }
      }, 0);
    } catch (Exception e) {  // its process is already dead
      unregisterPlaybackCallback(pcdb);
    }
  }

  @Override
  public void unregisterPlaybackCallback(IPlaybackConfigDispatcher pcdb) {
    if (pcdb == null) return;
    synchronized (listeners) {
      listeners.remove(pcdb.asBinder());
    }
  }

  /** AudioSystem.isStreamActive(STREAM_MUSIC): a player of that stream is started. No remote playback. */
  @Override
  public boolean isMusicActive(boolean remotely) {
    if (remotely) return false;
    synchronized (players) {
      for (AudioPlaybackConfiguration p : players.values()) {
        if (p.isActive() && AudioAttributes.toLegacyStreamType(p.getAudioAttributes()) == STREAM_MUSIC) return true;
      }
    }
    return false;
  }

  /** RecordingActivityMonitor: nothing records, there is no microphone. */
  @Override
  public List getActiveRecordingConfigurations() {
    return new ArrayList<>();
  }

  /** The device every sound goes to: the speaker (AudioSystem.DEVICE_OUT_SPEAKER). */
  private static List<AudioDeviceAttributes> speaker() {
    List<AudioDeviceAttributes> out = new ArrayList<>();
    out.add(new AudioDeviceAttributes(2, ""));
    return out;
  }

  @Override
  public List<AudioDeviceAttributes> getDevicesForAttributes(AudioAttributes attributes) {
    if (!granted("MODIFY_AUDIO_ROUTING") && !granted("QUERY_AUDIO_STATE")
        && !granted("MODIFY_AUDIO_SETTINGS_PRIVILEGED")) {
      throw new SecurityException("Access denied, requires: anyOf={android.permission.MODIFY_AUDIO_ROUTING, "
          + "android.permission.QUERY_AUDIO_STATE, android.permission.MODIFY_AUDIO_SETTINGS_PRIVILEGED}");
    }
    return getDevicesForAttributesUnprotected(attributes);
  }

  @Override
  public List<AudioDeviceAttributes> getDevicesForAttributesUnprotected(AudioAttributes attributes) {
    java.util.Objects.requireNonNull(attributes);
    return speaker();
  }

  /** AudioDeviceBroker.getAvailableCommunicationDevices: a speaker is one. */
  @Override
  public List<AudioDeviceAttributes> getAvailableCommunicationDevices() {
    return speaker();
  }

  /** AudioManager.RINGER_MODE_NORMAL: the ringer mode is never changed here. */
  @Override
  public int getRingerModeExternal() {
    return 2;
  }

  @Override
  public int getRingerModeInternal() {
    return 2;
  }

  @Override
  public boolean isValidRingerMode(int ringerMode) {
    return ringerMode >= 0 && ringerMode <= 2;
  }

  @Override
  public boolean isAudioServerRunning() {
    return true;
  }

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
    int[] defaults = (int[]) Reflect.getStatic(Reflect.type("android.media.AudioSystem"),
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

  /** The speaker's volume can be set (config_useFixedVolume is false). */
  @Override
  public boolean isVolumeFixed() {
    return false;
  }

  /** No Bluetooth adapter. */
  @Override
  public boolean isBluetoothA2dpOn() {
    return false;
  }

  /** AudioDeviceBroker.startWatchingRoutes: the speaker (MAIN_SPEAKER, no Bluetooth name), which never changes. */
  @Override
  public android.media.AudioRoutesInfo startWatchingRoutes(android.media.IAudioRoutesObserver observer) {
    return new android.media.AudioRoutesInfo();
  }
}
