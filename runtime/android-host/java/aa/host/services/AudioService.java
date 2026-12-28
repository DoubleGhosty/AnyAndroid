package aa.host.services;

import aa.host.Reflect;
import android.content.AttributionSource;
import android.media.AudioAttributes;
import android.media.AudioDeviceAttributes;
import android.media.AudioPlaybackConfiguration;
import android.media.IAudioModeDispatcher;
import android.media.IAudioService;
import android.media.ILoudnessCodecUpdatesDispatcher;
import android.media.IPlaybackConfigDispatcher;
import android.media.LoudnessCodecInfo;
import android.media.PlayerBase;
import android.media.audiopolicy.AudioProductStrategy;
import android.media.audiopolicy.AudioVolumeGroup;
import android.os.Binder;
import android.os.IBinder;
import android.os.UserHandle;
import android.view.KeyEvent;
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
 * their changes. The volumes and the ringer mode are {@link StreamVolumes}', the mode of a call {@link AudioModes}'.
 */
public final class AudioService extends IAudioService.Stub {
  private final PackageService packages;
  final StreamVolumes volumes;
  private final AudioModes modes;
  final RecordingMonitor recordings;
  private final LoudnessUpdates loudness = new LoudnessUpdates();

  public AudioService(PackageService packages) {
    super(LocalPermissionEnforcer.INSTANCE);
    this.packages = packages;
    this.volumes = new StreamVolumes(packages);
    this.recordings = new RecordingMonitor(packages, this::activityChanged);
    this.modes = new AudioModes(volumes, uid -> plays(uid, false) || recordings.records(uid, 0));
    AudioPlaybackConfiguration.sPlayerDeathMonitor = this::forget;
  }

  /** The device has started: its volumes are set before its first sound, its ringer mode announced. */
  static void systemReady() {
    AudioService audio = (AudioService) android.os.ServiceManager.getService("audio");
    audio.volumes.handler().post(audio.volumes::ensureReady);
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
    volumes.ensureReady();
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
    return volumes.granted(permission, Binder.getCallingUid());
  }

  /** What the real Stub's checks throw (@EnforcePermission, PermissionEnforcer.enforcePermissionAnyOf). */
  private void enforceAnyOf(String... permissions) {
    StringBuilder names = new StringBuilder();
    for (String p : permissions) {
      if (granted(p)) return;
      names.append(names.length() == 0 ? "" : ", ").append("android.permission.").append(p);
    }
    throw new SecurityException("Access denied, requires: " + (permissions.length == 1 ? names : "anyOf={" + names + "}"));
  }

  /** PlaybackActivityMonitor.isPlaybackActiveForUid; as in a call: USAGE_VOICE_COMMUNICATION and its signalling. */
  private boolean plays(int uid, boolean voice) {
    synchronized (players) {
      for (AudioPlaybackConfiguration p : players.values()) {
        if (!p.isActive() || p.getClientUid() != uid) continue;
        int usage = p.getAudioAttributes().getUsage();
        if (!voice || usage == 2 || usage == 3) return true;
      }
    }
    return false;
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

  /** updateAudioModeHandlers: who plays or records as in a call (MediaRecorder.AudioSource.VOICE_COMMUNICATION). */
  private void activityChanged() {
    modes.onPlaybackChanged(uid -> plays(uid, true) || recordings.records(uid, 7));
  }

  /** PlaybackActivityMonitor.dispatchPlaybackChange: each listener is told outside the locks. */
  private void playbackChanged(boolean released) {
    if (monitor != null) monitor.accept(configurations(true));
    activityChanged();
    loudness.playbackChanged(configurations(true));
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

  /** Any sound of that stream, of any process, one no player tells of (ToneGenerator) included. No remote playback. */
  @Override
  public boolean isMusicActive(boolean remotely) {
    return !remotely && StreamVolumes.isStreamActive(STREAM_MUSIC);
  }

  // --- recordings ---

  @Override
  public int trackRecorder(IBinder recorder) {
    return recordings.track(recorder);
  }

  @Override
  public void recorderEvent(int riid, int event) {
    recordings.event(riid, event);
  }

  @Override
  public void releaseRecorder(int riid) {
    recordings.release(riid);
  }

  @Override
  public List getActiveRecordingConfigurations() {
    return recordings.active(granted("MODIFY_AUDIO_ROUTING"));
  }

  @Override
  public void registerRecordingCallback(android.media.IRecordingConfigDispatcher rcdb) {
    recordings.register(rcdb, granted("MODIFY_AUDIO_ROUTING"));
  }

  @Override
  public void unregisterRecordingCallback(android.media.IRecordingConfigDispatcher rcdb) {
    recordings.unregister(rcdb);
  }

  /** mMicMuteFromApi, mMicMuteFromSwitch: either mutes the microphone of the device, for every application. */
  private boolean micMutedByApi, micMutedBySwitch;

  @Override
  public boolean isMicrophoneMuted() {
    return (Boolean) Reflect.callStatic(Reflect.type("android.media.AudioSystem"), "isMicrophoneMuted");
  }

  @Override
  public void setMicrophoneMute(boolean on, String callingPackage, int userId, String attributionTag) {
    int uid = Binder.getCallingUid();
    AppOpsService ops = (AppOpsService) android.os.ServiceManager.getService("appops");
    if (!on && ops.noteMode(OP_MUTE_MICROPHONE, uid, callingPackage) != AppOpsService.MODE_ALLOWED) return;
    if (!volumes.mayChangeSettings(uid)) {
      System.err.println("W/AudioService: Audio Settings Permission Denial: setMicrophoneMute() from pid="
          + Binder.getCallingPid() + ", uid=" + uid);
      return;
    }
    synchronized (this) {
      micMutedByApi = on;
      applyMicrophoneMute();
    }
  }

  @Override
  public void setMicrophoneMuteFromSwitch(boolean on) {
    if (Binder.getCallingUid() != 1000) {
      System.err.println("E/AudioService: setMicrophoneMuteFromSwitch() called from non system user!");
      return;
    }
    synchronized (this) {
      micMutedBySwitch = on;
      applyMicrophoneMute();
    }
  }

  /** AppOpsManager.OP_MUTE_MICROPHONE. */
  private static final int OP_MUTE_MICROPHONE = 44;

  /** setMicrophoneMuteNoCallerCheck. */
  private void applyMicrophoneMute() {
    boolean muted = micMutedByApi || micMutedBySwitch;
    if (isMicrophoneMuted() == muted) return;
    Reflect.callStatic(Reflect.type("android.media.AudioSystem"), "muteMicrophone", muted);
    android.content.Intent changed = new android.content.Intent("android.media.action.MICROPHONE_MUTE_CHANGED");
    // FLAG_RECEIVER_REGISTERED_ONLY, FLAG_RECEIVER_FOREGROUND
    changed.addFlags(0x40000000 | 0x10000000);
    volumes.handler().post(() -> ActivityTaskService.sActivityService.sendSystemBroadcast(changed));
  }

  /** The device every sound goes to: the speaker (AudioSystem.DEVICE_OUT_SPEAKER). */
  private static List<AudioDeviceAttributes> speaker() {
    List<AudioDeviceAttributes> out = new ArrayList<>();
    out.add(new AudioDeviceAttributes(2, ""));
    return out;
  }

  @Override
  public List<AudioDeviceAttributes> getDevicesForAttributes(AudioAttributes attributes) {
    enforceAnyOf("MODIFY_AUDIO_ROUTING", "QUERY_AUDIO_STATE", "MODIFY_AUDIO_SETTINGS_PRIVILEGED");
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

  // --- ringer mode ---

  @Override
  public int getRingerModeExternal() {
    return volumes.ringerMode(true);
  }

  @Override
  public int getRingerModeInternal() {
    return volumes.ringerMode(false);
  }

  @Override
  public boolean isValidRingerMode(int ringerMode) {
    return StreamVolumes.isValidRingerMode(ringerMode);
  }

  @Override
  public void setRingerModeExternal(int ringerMode, String caller) {
    if (volumes.blocked("setRingerMode", null, Binder.getCallingUid())) return;
    volumes.setRingerModeExternal(ringerMode, caller);
  }

  /** enforceVolumeController. */
  @Override
  public void setRingerModeInternal(int ringerMode, String caller) {
    if (!granted("STATUS_BAR_SERVICE")) {
      throw new SecurityException("Only SystemUI can setRingerModeInternal: Neither user " + Binder.getCallingUid()
          + " nor current process has android.permission.STATUS_BAR_SERVICE.");
    }
    volumes.setRingerMode(ringerMode, caller, false);
  }

  /** Without a vibrator (mHasVibrator): AudioManager.VIBRATE_SETTING_OFF, and setting it does nothing. */
  @Override
  public int getVibrateSetting(int vibrateType) {
    return 0;
  }

  @Override
  public void setVibrateSetting(int vibrateType, int vibrateSetting) {}

  @Override
  public boolean shouldVibrate(int vibrateType) {
    return false;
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

  // --- mode ---

  @Override
  public int getMode() {
    return modes.mode();
  }

  @Override
  public void setMode(int mode, IBinder cb, String callingPackage) {
    modes.setMode(mode, cb);
  }

  @Override
  public void registerModeDispatcher(IAudioModeDispatcher dispatcher) {
    modes.register(dispatcher);
  }

  @Override
  public void unregisterModeDispatcher(IAudioModeDispatcher dispatcher) {
    modes.unregister(dispatcher);
  }

  /** mIsCallScreeningModeSupported: the audio HAL of a device without telephony does not have it. */
  @Override
  public boolean isCallScreeningModeSupported() {
    return false;
  }

  @Override
  public boolean isSpeakerphoneOn() {
    return modes.isSpeakerOn();
  }

  @Override
  public void setSpeakerphoneOn(IBinder cb, boolean on, AttributionSource attributionSource) {
    if (attributionSource != null) modes.setSpeaker(cb, on);
  }

  /** mBtScoOnByApp: what an application said, for the applications that ask; there is no Bluetooth to turn on. */
  private volatile boolean btScoOnByApp;

  @Override
  public boolean isBluetoothScoOn() {
    return btScoOnByApp;
  }

  @Override
  public void setBluetoothScoOn(boolean on) {
    int uid = Binder.getCallingUid();
    if (!volumes.mayChangeSettings(uid)) {
      System.err.println("W/AudioService: Audio Settings Permission Denial: setBluetoothScoOn() from uid=" + uid);
      return;
    }
    if (uid % 100000 >= 10000) btScoOnByApp = on;
  }

  // --- volumes ---

  @Override
  public int getStreamVolume(int streamType) {
    return volumes.volume(streamType);
  }

  @Override
  public int getStreamMaxVolume(int streamType) {
    return volumes.max(streamType);
  }

  @Override
  public int getStreamMinVolume(int streamType) {
    return volumes.min(streamType);
  }

  @Override
  public int getLastAudibleStreamVolume(int streamType) {
    enforceAnyOf("QUERY_AUDIO_STATE");
    return volumes.lastAudible(streamType);
  }

  @Override
  public boolean isStreamMute(int streamType) {
    return volumes.isMuted(streamType);
  }

  @Override
  public boolean isStreamAffectedByMute(int streamType) {
    return StreamVolumes.isAffectedByMute(streamType);
  }

  @Override
  public boolean isStreamMutableByUi(int streamType) {
    return StreamVolumes.isMutableByUi(streamType);
  }

  @Override
  public boolean isStreamAffectedByRingerMode(int streamType) {
    return volumes.isAffectedByRinger(streamType);
  }

  @Override
  public int getStreamTypeAlias(int streamType) {
    enforceAnyOf("MODIFY_AUDIO_SETTINGS_PRIVILEGED");
    return volumes.aliasOf(streamType);
  }

  @Override
  public int getUiSoundsStreamType() {
    return volumes.aliasOf(StreamVolumes.SYSTEM);
  }

  /** config_handleVolumeAliasesUsingVolumeGroups is false. */
  @Override
  public boolean isVolumeControlUsingVolumeGroups() {
    enforceAnyOf("MODIFY_AUDIO_SETTINGS_PRIVILEGED");
    return false;
  }

  @Override
  public void setStreamVolume(int streamType, int index, int flags, String callingPackage) {
    setStreamVolumeWithAttribution(streamType, index, flags, callingPackage, null);
  }

  @Override
  public void setStreamVolumeWithAttribution(int streamType, int index, int flags, String callingPackage, String attributionTag) {
    if (volumes.blocked("setStreamVolume", callingPackage, Binder.getCallingUid())) return;
    volumes.setByCaller(streamType, index, flags, callingPackage);
  }

  @Override
  public void adjustStreamVolume(int streamType, int direction, int flags, String callingPackage) {
    adjustStreamVolumeWithAttribution(streamType, direction, flags, callingPackage, null);
  }

  @Override
  public void adjustStreamVolumeWithAttribution(int streamType, int direction, int flags, String callingPackage,
      String attributionTag) {
    if (volumes.blocked("adjustStreamVolume", callingPackage, Binder.getCallingUid())) return;
    volumes.adjustByCaller(streamType, direction, flags, callingPackage);
  }

  /** AudioManager.adjustVolume: to the media session that plays, else to the stream that is heard. */
  @Override
  public void adjustVolume(int direction, int flags) {
    adjustThroughSessions("adjustVolume", StreamVolumes.USE_DEFAULT_STREAM_TYPE, direction, flags);
  }

  @Override
  public void adjustSuggestedStreamVolume(int direction, int suggestedStreamType, int flags) {
    adjustThroughSessions("adjustSuggestedStreamVolume", suggestedStreamType, direction, flags);
  }

  /** To MediaSessionManager.dispatchAdjustVolume, with the caller's own uid and package for its app operation. */
  private void adjustThroughSessions(String method, int stream, int direction, int flags) {
    int uid = Binder.getCallingUid();
    if (volumes.blocked(method, null, uid)) return;
    String[] own = packages.getPackagesForUid(uid);
    String caller = own == null || own.length == 0 ? "android" : own[0];
    MediaSessionService sessions = (MediaSessionService) android.os.ServiceManager.getService("media_session");
    sessions.adjustVolume(caller, caller, Binder.getCallingPid(), uid, false, stream, direction, flags, false);
  }

  private static final int SYSTEM_UID = 1000;

  private static void enforceSystem() {
    if (Binder.getCallingUid() != SYSTEM_UID) throw new SecurityException("Should only be called from system process");
  }

  @Override
  public void adjustSuggestedStreamVolumeForUid(int streamType, int direction, int flags, String packageName, int uid, int pid,
      UserHandle userHandle, int targetSdkVersion) {
    enforceSystem();
    volumes.adjustSuggested(direction, streamType, flags, packageName, uid);
  }

  @Override
  public void adjustStreamVolumeForUid(int streamType, int direction, int flags, String packageName, int uid, int pid,
      UserHandle userHandle, int targetSdkVersion) {
    enforceSystem();
    volumes.adjust(streamType, direction, flags, packageName, uid);
  }

  @Override
  public void setStreamVolumeForUid(int streamType, int index, int flags, String packageName, int uid, int pid,
      UserHandle userHandle, int targetSdkVersion) {
    enforceSystem();
    volumes.set(streamType, index, flags, packageName, uid);
  }

  /** A volume key without a session to receive it: on the press; no television, whose steps go to an amplifier. */
  @Override
  public void handleVolumeKey(KeyEvent event, boolean isOnTv, String callingPackage, String caller) {
    if (event.getAction() != 0) return;
    int direction;
    switch (event.getKeyCode()) {
      case 24:  // KEYCODE_VOLUME_UP
        direction = StreamVolumes.ADJUST_RAISE;
        break;
      case 25:  // KEYCODE_VOLUME_DOWN
        direction = StreamVolumes.ADJUST_LOWER;
        break;
      case 164:  // KEYCODE_VOLUME_MUTE
        if (event.getRepeatCount() != 0) return;
        direction = StreamVolumes.ADJUST_TOGGLE_MUTE;
        break;
      default:
        System.err.println("E/AudioService: Invalid key code " + event.getKeyCode() + " sent by " + callingPackage);
        return;
    }
    volumes.adjustSuggested(direction, StreamVolumes.USE_DEFAULT_STREAM_TYPE,
        StreamVolumes.FLAG_SHOW_UI | StreamVolumes.FLAG_PLAY_SOUND | StreamVolumes.FLAG_FROM_KEY, callingPackage, Binder.getCallingUid());
  }

  @Override
  public boolean isMasterMute() {
    return (Boolean) Reflect.callStatic(Reflect.type("android.media.AudioSystem"), "getMasterMute");
  }

  // --- volumes by attributes and by group ---

  @Override
  public int getVolumeGroupIdForAttributes(AudioAttributes attributes, int zoneId) {
    enforceAnyOf("MODIFY_AUDIO_ROUTING", "QUERY_AUDIO_STATE", "MODIFY_AUDIO_SETTINGS_PRIVILEGED");
    java.util.Objects.requireNonNull(attributes, "Audio attributes must not be null");
    // getVolumeGroupIdForAudioAttributes asks this service for the strategies.
    long token = Binder.clearCallingIdentity();
    try {
      return AudioProductStrategy.getVolumeGroupIdForAudioAttributes(attributes, zoneId, true);
    } finally {
      Binder.restoreCallingIdentity(token);
    }
  }

  @Override
  public List<AudioVolumeGroup> getAudioVolumeGroups() {
    enforceAnyOf("MODIFY_AUDIO_SETTINGS_PRIVILEGED", "MODIFY_AUDIO_ROUTING");
    return StreamVolumes.groups();
  }

  @Override
  public List<AudioProductStrategy> getAudioProductStrategies(boolean filterInternal) {
    enforceAnyOf("MODIFY_AUDIO_ROUTING", "QUERY_AUDIO_STATE", "MODIFY_AUDIO_SETTINGS_PRIVILEGED");
    ArrayList<AudioProductStrategy> all = new ArrayList<>();
    AudioProductStrategy.native_list_audio_product_strategies(all);
    return filterInternal ? AudioProductStrategy.filterNonInternalStrategies(all) : all;
  }

  private static int groupStream(int groupId) {
    int stream = StreamVolumes.streamOfGroup(groupId);
    if (stream == -1) System.err.println("E/AudioService: no volume group found for id " + groupId);
    return stream;
  }

  @Override
  public void setVolumeGroupVolumeIndex(int groupId, int index, int flags, String callingPackage, String attributionTag) {
    enforceAnyOf("MODIFY_AUDIO_SETTINGS_PRIVILEGED", "MODIFY_AUDIO_ROUTING");
    int stream = groupStream(groupId);
    if (stream != -1) volumes.set(stream, index, flags, callingPackage, Binder.getCallingUid());
  }

  @Override
  public int getVolumeGroupVolumeIndex(int groupId) {
    enforceAnyOf("MODIFY_AUDIO_SETTINGS_PRIVILEGED", "MODIFY_AUDIO_ROUTING");
    int stream = groupStream(groupId);
    return stream == -1 ? 0 : volumes.volume(stream);
  }

  @Override
  public int getVolumeGroupMaxVolumeIndex(int groupId) {
    enforceAnyOf("MODIFY_AUDIO_SETTINGS_PRIVILEGED", "MODIFY_AUDIO_ROUTING");
    int stream = groupStream(groupId);
    return stream == -1 ? 0 : volumes.max(stream);
  }

  @Override
  public int getVolumeGroupMinVolumeIndex(int groupId) {
    enforceAnyOf("MODIFY_AUDIO_SETTINGS_PRIVILEGED", "MODIFY_AUDIO_ROUTING");
    int stream = groupStream(groupId);
    return stream == -1 ? 0 : volumes.min(stream);
  }

  @Override
  public int getLastAudibleVolumeForVolumeGroup(int groupId) {
    enforceAnyOf("QUERY_AUDIO_STATE");
    int stream = groupStream(groupId);
    return stream == -1 ? 0 : volumes.lastAudible(stream);
  }

  @Override
  public boolean isVolumeGroupMuted(int groupId) {
    int stream = groupStream(groupId);
    return stream != -1 && volumes.isMuted(stream);
  }

  @Override
  public void adjustVolumeGroupVolume(int groupId, int direction, int flags, String callingPackage) {
    volumes.adjustGroup(groupId, direction, flags, callingPackage);
  }

  // --- spatializer ---
  // ro.audio.spatializer_enabled is not set in the image: SpatializerHelper.init leaves it STATE_NOT_SUPPORTED for good,
  // which is what these answer. Nothing being ever dispatched, the callbacks are not kept.

  /** mCapableSpatLevel: SPATIALIZER_IMMERSIVE_LEVEL_NONE. */
  @Override
  public int getSpatializerImmersiveAudioLevel() {
    return 0;
  }

  @Override
  public boolean isSpatializerEnabled() {
    return false;
  }

  @Override
  public boolean isSpatializerAvailable() {
    return false;
  }

  @Override
  public boolean isSpatializerAvailableForDevice(AudioDeviceAttributes device) {
    enforceAnyOf("MODIFY_DEFAULT_AUDIO_EFFECTS");
    java.util.Objects.requireNonNull(device);
    return false;
  }

  @Override
  public boolean hasHeadTracker(AudioDeviceAttributes device) {
    enforceAnyOf("MODIFY_DEFAULT_AUDIO_EFFECTS");
    java.util.Objects.requireNonNull(device);
    return false;
  }

  @Override
  public boolean isHeadTrackerAvailable() {
    return false;
  }

  @Override
  public boolean canBeSpatialized(AudioAttributes attributes, android.media.AudioFormat format) {
    java.util.Objects.requireNonNull(attributes);
    java.util.Objects.requireNonNull(format);
    return false;
  }

  @Override
  public List<Integer> getSpatializedChannelMasks() {
    return new ArrayList<>();
  }

  @Override
  public void registerSpatializerCallback(android.media.ISpatializerCallback cb) {
    java.util.Objects.requireNonNull(cb);
  }

  @Override
  public void unregisterSpatializerCallback(android.media.ISpatializerCallback cb) {
    java.util.Objects.requireNonNull(cb);
  }

  @Override
  public void registerSpatializerHeadTrackerAvailableCallback(android.media.ISpatializerHeadTrackerAvailableCallback cb,
      boolean register) {
    java.util.Objects.requireNonNull(cb);
  }

  // --- loudness of the decoders ---

  @Override
  public void registerLoudnessCodecUpdatesDispatcher(ILoudnessCodecUpdatesDispatcher dispatcher) {
    loudness.register(dispatcher);
  }

  @Override
  public void unregisterLoudnessCodecUpdatesDispatcher(ILoudnessCodecUpdatesDispatcher dispatcher) {
    loudness.unregister(dispatcher);
  }

  @Override
  public void startLoudnessCodecUpdates(int sessionId) {
    loudness.start(sessionId, activeConfigurations());
  }

  @Override
  public void stopLoudnessCodecUpdates(int sessionId) {
    loudness.stop(sessionId);
  }

  @Override
  public void addLoudnessCodecInfo(int sessionId, int mediaCodecHash, LoudnessCodecInfo codecInfo) {
    loudness.add(sessionId, mediaCodecHash, codecInfo, activeConfigurations());
  }

  @Override
  public void removeLoudnessCodecInfo(int sessionId, LoudnessCodecInfo codecInfo) {
    loudness.remove(sessionId, codecInfo);
  }

  @Override
  public android.os.PersistableBundle getLoudnessParams(LoudnessCodecInfo codecInfo) {
    return loudness.parameters(codecInfo);
  }

  private List<AudioPlaybackConfiguration> activeConfigurations() {
    List<AudioPlaybackConfiguration> out = configurations(true);
    out.removeIf(p -> !p.isActive());
    return out;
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
