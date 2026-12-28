package aa.host.services;

import aa.host.Reflect;
import android.content.ContentResolver;
import android.content.Intent;
import android.content.pm.ApplicationInfo;
import android.content.res.Resources;
import android.media.audiopolicy.AudioVolumeGroup;
import android.os.Binder;
import android.os.Handler;
import android.os.HandlerThread;
import android.os.ServiceManager;
import android.provider.Settings;
import java.util.List;

/**
 * The volumes and the ringer mode of AudioService (Android 17: VolumeStreamState, VolumeGroupState, setRingerMode), for a
 * device with one output, its speaker. A stream has an index in tenths of a step, follows the stream it is aliased to, and
 * is muted by itself or by the ringer mode; the mixer of every process applies it (AudioSystem.setStreamVolumeIndexAS).
 * The indices are kept in Settings.System under AudioService's names ("volume_music_speaker"), the ringer mode in
 * Settings.Global, both written half a second after a change.
 *
 * Every volume group of the policy that has a stream has only one: the group is that stream (the one without,
 * AUDIO_STREAM_CALL_ASSISTANT, is answered as an unknown one). The two caches of
 * AudioManager are never made valid (clearVolumeCache is not called), so that a client asks each time.
 *
 * Not done: "do not disturb" is not turned on by a silent ringer mode set by an application (ZenModeHelper; the
 * notification service has no zen mode), the volume panel (IVolumeController, FLAG_SHOW_UI) and its sound, the volumes of
 * other devices, vibration (the device has no vibrator: a vibrating ringer mode is a silent one).
 */
final class StreamVolumes {
  static final int VOICE_CALL = 0, SYSTEM = 1, RING = 2, MUSIC = 3, ALARM = 4, NOTIFICATION = 5, BLUETOOTH_SCO = 6,
      SYSTEM_ENFORCED = 7, DTMF = 8, TTS = 9, ACCESSIBILITY = 10, ASSISTANT = 11;
  private static final int STREAMS = 12;
  /** AudioManager.USE_DEFAULT_STREAM_TYPE. */
  static final int USE_DEFAULT_STREAM_TYPE = Integer.MIN_VALUE;

  /** AudioManager.ADJUST_*. */
  static final int ADJUST_LOWER = -1, ADJUST_SAME = 0, ADJUST_RAISE = 1, ADJUST_MUTE = -100, ADJUST_UNMUTE = 100,
      ADJUST_TOGGLE_MUTE = 101;
  /** AudioManager.FLAG_*. */
  static final int FLAG_SHOW_UI = 1, FLAG_ALLOW_RINGER_MODES = 2, FLAG_PLAY_SOUND = 4, FLAG_VIBRATE = 16,
      FLAG_BLUETOOTH_ABS_VOLUME = 64, FLAG_FROM_KEY = 4096, FLAG_ABSOLUTE_VOLUME = 8192;
  static final int SILENT = 0, VIBRATE = 1, NORMAL = 2;

  private static final int DEVICE_OUT_SPEAKER = 0x2, DEVICE_OUT_DEFAULT = 0x40000000;
  private static final int PERSIST_DELAY = 500;
  private static final int FLAG_RECEIVER_REPLACE_PENDING = 0x20000000;
  private static final int FLAG_RECEIVER_FOREGROUND = 0x10000000;
  /** Intent.FLAG_RECEIVER_REGISTERED_ONLY_BEFORE_BOOT. */
  private static final int FLAG_RECEIVER_REGISTERED_ONLY_BEFORE_BOOT = 0x04000000;
  /** Build.VERSION_CODES.N, CINNAMON_BUN. */
  private static final int N = 24, CINNAMON_BUN = 37;
  /** AppOpsManager.OP_CONTROL_AUDIO, OP_CONTROL_AUDIO_PARTIAL, and STREAM_VOLUME_OPS by stream. */
  private static final int OP_CONTROL_AUDIO = 154, OP_CONTROL_AUDIO_PARTIAL = 155;
  private static final int[] STREAM_VOLUME_OPS = {34, 36, 35, 36, 37, 38, 39, 36, 36, 36, 64, 36};

  /** AudioService.MAX_STREAM_VOLUME and MIN_STREAM_VOLUME, then what the configuration of the image makes of them. */
  private static final int[] MAX = {5, 7, 7, 15, 7, 7, 15, 7, 15, 15, 15, 15};
  private static final int[] MIN = {1, 0, 0, 0, 1, 0, 0, 0, 0, 0, 1, 0};
  /** STREAM_VOLUME_ALIAS_VOICE and _DEFAULT are the same but for DTMF; the notifications have their own volume
   * (config_alias_ring_notif_stream_types), as the assistant; -1: STREAM_BLUETOOTH_SCO is the voice call's. */
  private static final int[] ALIAS = {VOICE_CALL, RING, RING, MUSIC, ALARM, NOTIFICATION, -1, RING, RING, MUSIC, MUSIC,
      ASSISTANT};

  private static final Class<?> AUDIO_SYSTEM = Reflect.type("android.media.AudioSystem");

  private final PackageService packages;
  private final StreamState[] streams = new StreamState[STREAMS];
  private final int[] alias = ALIAS.clone();
  private boolean ready;
  private boolean voice;
  private boolean voiceMode;
  private int ringerMode = NORMAL;
  private int ringerModeExternal = NORMAL;
  private int affectedByRinger = 1 << RING | 1 << NOTIFICATION | 1 << SYSTEM | 1 << SYSTEM_ENFORCED;
  /** sRingerAndZenModeMutedStreams. */
  private int mutedByRinger;
  /** Told of the music stream's volume (the default route of "media_router" has it). */
  private volatile Runnable musicListener;
  private Handler handler;
  /** AudioModes' mode, for the active stream. */
  volatile int mode;

  StreamVolumes(PackageService packages) {
    this.packages = packages;
  }

  /** mAudioHandler. */
  synchronized Handler handler() {
    if (handler == null) {
      HandlerThread thread = new HandlerThread("AudioService");
      thread.start();
      handler = new Handler(thread.getLooper());
    }
    return handler;
  }

  void setMusicListener(Runnable listener) {
    musicListener = listener;
  }

  private static int integer(String name, int byDefault) {
    Resources res = Resources.getSystem();
    int id = res.getIdentifier(name, "integer", "android");
    return id == 0 ? byDefault : res.getInteger(id);
  }

  private static ContentResolver resolver() {
    return (ContentResolver) Reflect.call(android.app.ActivityThread.currentSystemContext(), "getContentResolver");
  }

  private static int audioSystem(String method, Object... args) {
    return (Integer) Reflect.callStatic(AUDIO_SYSTEM, method, args);
  }

  /** A stream of this device, of any process, plays or has just played (AudioSystem.isStreamActive). */
  static boolean isStreamActive(int stream) {
    return (Boolean) Reflect.callStatic(AUDIO_SYSTEM, "isStreamActive", stream, 0);
  }

  // --- the state of the streams ---

  /** VolumeStreamState. */
  private final class StreamState {
    final int stream;
    int min;
    int max;
    float stepFactor = 1;
    /** By device; the speaker has the default's index until one is set. */
    int byDefault;
    int speaker = -1;
    boolean muted;

    StreamState(int stream) {
      this.stream = stream;
      min = MIN[stream] * 10;
      max = MAX[stream] * 10;
      if (stream == VOICE_CALL) {
        // updateIndexFactors: the call has the steps of a Bluetooth headset, over the range of its curve.
        max = MAX[BLUETOOTH_SCO] * 10;
        stepFactor = (float) (max - min) / (float) (MAX[stream] * 10 - min);
      }
    }

    int index() {
      return speaker == -1 ? byDefault : speaker;
    }

    int valid(int index) {
      return Math.max(min, Math.min(index, max));
    }

    boolean isCall() {
      return stream == VOICE_CALL;
    }

    boolean isMutable() {
      return isAffectedByMute(stream) && (min == 0 || isCall());
    }

    String setting() {
      return ((String[]) Reflect.getStatic(Reflect.type("android.provider.Settings$System"), "VOLUME_SETTINGS_INT"))[stream];
    }

    /** readSettings; the system's own sounds follow the ringer. */
    void read() {
      int def = ((int[]) Reflect.getStatic(AUDIO_SYSTEM, "DEFAULT_STREAM_VOLUME"))[stream];
      if (stream == RING) def = integer("config_audio_ring_vol_default", def);
      if (stream == NOTIFICATION) def = integer("config_audio_notif_vol_default", def);
      String name = setting();
      if (stream == SYSTEM || stream == SYSTEM_ENFORCED || name == null || name.isEmpty()) {
        byDefault = stream == SYSTEM || stream == SYSTEM_ENFORCED ? 10 * def : valid(10 * def);
        return;
      }
      ContentResolver cr = resolver();
      byDefault = valid(10 * Settings.System.getInt(cr, name, def));
      int saved = Settings.System.getInt(cr, name + "_" + Reflect.callStatic(AUDIO_SYSTEM, "getOutputDeviceName", DEVICE_OUT_SPEAKER), -1);
      if (saved != -1) speaker = valid(10 * saved);
    }

    /** setStreamVolumeIndex: with ringMyCar, a muted stream keeps its index and is told muted. */
    private void apply(int index, int device) {
      int steps = (index + 5) / 10;
      if (steps != 0) steps = (int) (min + (steps * 10 - min) / stepFactor + 5) / 10;
      audioSystem("setStreamVolumeIndexAS", stream, steps, muted, device);
    }

    void applyAll() {
      if (speaker != -1) apply(speaker, DEVICE_OUT_SPEAKER);
      apply(byDefault, DEVICE_OUT_DEFAULT);
    }

    /** setIndex, on the speaker: the streams that follow this one, then the mute of an index of 0, then the broadcast. */
    boolean setIndex(int wanted) {
      int before = index();
      int index = valid(wanted);
      boolean changed = before != index;
      speaker = index;
      for (int s = STREAMS - 1; s >= 0; s--) {
        StreamState other = streams[s];
        if (other != null && s != stream && alias[s] == stream && (changed || other.speaker == -1)) {
          other.setIndex(rescaleIndex(index, stream, s));
        }
      }
      if (!changed) return false;
      // updateVolumeGroupIndex: a group whose index becomes 0 is muted, and its stream with it.
      if (isMutable() && !muted && (index + 5) / 10 == 0 && !isCall()) mute(true);
      int steps = (index + 5) / 10, stepsBefore = (before + 5) / 10;
      if (steps != stepsBefore) {
        Intent intent = new Intent("android.media.VOLUME_CHANGED_ACTION");
        intent.putExtra("android.media.EXTRA_VOLUME_STREAM_TYPE", stream);
        intent.putExtra("android.media.EXTRA_VOLUME_STREAM_VALUE", steps);
        intent.putExtra("android.media.EXTRA_PREV_VOLUME_STREAM_VALUE", stepsBefore);
        intent.putExtra("android.media.EXTRA_VOLUME_STREAM_TYPE_ALIAS", alias[stream]);
        broadcast(intent, false);
        if (stream == MUSIC) musicChanged();
      }
      return true;
    }

    /** mute: what the ringer mode has muted only the ringer mode unmutes. */
    boolean mute(boolean state) {
      if (state == muted) return false;
      if (!state && (mutedByRinger & 1 << stream) != 0) return false;
      muted = state;
      applyAll();
      Intent intent = new Intent("android.media.STREAM_MUTE_CHANGED_ACTION");
      intent.putExtra("android.media.EXTRA_STREAM_VOLUME_MUTED", state);
      intent.putExtra("android.media.EXTRA_VOLUME_STREAM_TYPE", stream);
      broadcast(intent, false);
      if (stream == MUSIC) musicChanged();
      return true;
    }

    /** setAllIndexes: the indices of the stream it now follows. */
    void follow(StreamState source) {
      if (source == this) return;
      byDefault = valid(rescaleIndex(source.byDefault, source.stream, stream));
      if (source.speaker != -1) setIndex(rescaleIndex(source.speaker, source.stream, stream));
    }

    private final Runnable persist = () -> {
      int index;
      synchronized (StreamVolumes.this) {
        index = (index() + 5) / 10;
      }
      Settings.System.putInt(resolver(),
          setting() + "_" + Reflect.callStatic(AUDIO_SYSTEM, "getOutputDeviceName", DEVICE_OUT_SPEAKER), index);
    };

    /** setDeviceVolume, persistVolume: this stream and those that follow it are applied, then this one is saved. */
    void applyAndPersist() {
      applyAll();
      for (int s = STREAMS - 1; s >= 0; s--) {
        if (streams[s] != null && s != stream && alias[s] == stream) streams[s].applyAll();
      }
      if (stream != SYSTEM_ENFORCED) later(persist);
    }
  }

  private void later(Runnable what) {
    Handler h = handler();
    h.removeCallbacks(what);
    h.postDelayed(what, PERSIST_DELAY);
  }

  private void musicChanged() {
    Runnable listener = musicListener;
    if (listener != null) handler().post(listener);
  }

  /** sendBroadcastToAll, sendStickyBroadcastToAll: in order, outside the locks of the volumes. */
  private void broadcast(Intent intent, boolean sticky) {
    intent.addFlags(FLAG_RECEIVER_FOREGROUND | FLAG_RECEIVER_REGISTERED_ONLY_BEFORE_BOOT);
    handler().post(() -> {
      if (sticky) {
        ActivityTaskService.sActivityService.sendStickySystemBroadcast(intent);
      } else {
        ActivityTaskService.sActivityService.sendSystemBroadcast(intent);
      }
    });
  }

  /**
   * What the constructor of AudioService and onSystemReady do, at the first need: the ranges, the volumes saved by the
   * last run, given to the mixer, then the ringer mode and its two sticky broadcasts.
   */
  synchronized void ensureReady() {
    if (ready) return;
    ready = true;
    long token = Binder.clearCallingIdentity();
    try {
      Object context = android.app.ActivityThread.currentSystemContext();
      // AudioSystem.PLATFORM_VOICE.
      voice = audioSystem("getPlatformType", context) == 1;
      if (!voice) alias[DTMF] = MUSIC;
      MIN[ALARM] = integer("config_audio_alarm_min_vol", MIN[ALARM]);
      MAX[RING] = integer("config_audio_ring_vol_steps", MAX[RING]);
      MAX[NOTIFICATION] = integer("config_audio_notif_vol_steps", MAX[NOTIFICATION]);
      for (AudioVolumeGroup group : groups()) {
        for (int s : group.getLegacyStreamTypes()) {
          if (s < 0 || s >= STREAMS || s == BLUETOOTH_SCO) continue;
          audioSystem("setMinVolumeIndexForGroup", group.getId(), MIN[s]);
          audioSystem("setMaxVolumeIndexForGroup", group.getId(), MAX[s]);
        }
      }
      for (int s = 0; s < STREAMS; s++) {
        if (s == BLUETOOTH_SCO) continue;
        StreamState state = new StreamState(s);
        state.read();
        streams[s] = state;
      }
      // checkAllAliasStreamVolumes; nobody has seen the volumes before: no broadcast.
      for (StreamState state : streams) {
        if (state == null || alias[state.stream] == state.stream) continue;
        StreamState source = streams[alias[state.stream]];
        state.byDefault = state.valid(rescaleIndex(source.byDefault, source.stream, state.stream));
        if (source.speaker != -1) state.speaker = state.valid(rescaleIndex(source.speaker, source.stream, state.stream));
      }
      updateDtmfAffected();
      int saved = Settings.Global.getInt(resolver(), "mode_ringer", NORMAL);
      if (!isValidRingerMode(saved)) saved = NORMAL;
      ringerMode = ringerModeExternal = saved == VIBRATE ? SILENT : saved;
      // A stream saved at 0 is muted, as its group is.
      for (StreamState state : streams) {
        if (state != null && state.isMutable() && !state.isCall() && state.index() == 0) state.muted = true;
      }
      if (ringerMode != NORMAL) {
        for (StreamState state : streams) {
          if (state == null || (affectedByRinger & 1 << state.stream) == 0) continue;
          mutedByRinger |= 1 << state.stream;
          state.muted = true;
        }
      }
      for (StreamState state : streams) if (state != null) state.applyAll();
      broadcastRingerMode("android.media.RINGER_MODE_CHANGED", ringerModeExternal);
      broadcastRingerMode("android.media.INTERNAL_RINGER_MODE_CHANGED_ACTION", ringerMode);
    } finally {
      Binder.restoreCallingIdentity(token);
    }
  }

  private static int range(int[] bounds, int stream) {
    return bounds[stream] * 10;
  }

  private int minOf(int stream) {
    return streams[stream] == null ? range(MIN, stream) : streams[stream].min;
  }

  private int maxOf(int stream) {
    return streams[stream] == null ? range(MAX, stream) : streams[stream].max;
  }

  private int rescaleIndex(int index, int from, int to) {
    int srcRange = maxOf(from) - minOf(from);
    int dstRange = maxOf(to) - minOf(to);
    if (srcRange == 0) return minOf(to);
    return minOf(to) + ((index - minOf(from)) * dstRange + srcRange / 2) / srcRange;
  }

  private int rescaleStep(int step, int from, int to) {
    int srcRange = maxOf(from) - minOf(from);
    int dstRange = maxOf(to) - minOf(to);
    return srcRange == 0 ? 0 : (step * dstRange + srcRange / 2) / srcRange;
  }

  /** replaceBtScoStreamWithVoiceCall, ensureValidStreamType. */
  private static int valid(int stream) {
    if (stream == BLUETOOTH_SCO) return VOICE_CALL;
    if (stream < 0 || stream >= STREAMS) throw new IllegalArgumentException("Bad stream type " + stream);
    return stream;
  }

  private static void ensureValidDirection(int direction) {
    if ((direction < ADJUST_LOWER || direction > ADJUST_RAISE) && !isMuteAdjust(direction)) {
      throw new IllegalArgumentException("Bad direction " + direction);
    }
  }

  private static boolean isMuteAdjust(int direction) {
    return direction == ADJUST_MUTE || direction == ADJUST_UNMUTE || direction == ADJUST_TOGGLE_MUTE;
  }

  // --- what an application reads ---

  synchronized int volume(int stream) {
    ensureReady();
    StreamState s = streams[valid(stream)];
    return s.muted ? 0 : (s.index() + 5) / 10;
  }

  synchronized int lastAudible(int stream) {
    ensureReady();
    return (streams[valid(stream)].index() + 5) / 10;
  }

  synchronized int max(int stream) {
    ensureReady();
    return (streams[valid(stream)].max + 5) / 10;
  }

  synchronized int min(int stream) {
    ensureReady();
    return (streams[valid(stream)].min + 5) / 10;
  }

  boolean isMuted(int stream) {
    int s = valid(stream == USE_DEFAULT_STREAM_TYPE ? activeStream(stream) : stream);
    synchronized (this) {
      ensureReady();
      return streams[s].muted;
    }
  }

  /** mMuteAffectedStreams: AudioSystem.DEFAULT_MUTE_STREAMS_AFFECTED and, with a volume of its own, the assistant. */
  static boolean isAffectedByMute(int stream) {
    int affected = (Integer) Reflect.getStatic(AUDIO_SYSTEM, "DEFAULT_MUTE_STREAMS_AFFECTED") | 1 << ASSISTANT;
    return (affected & 1 << valid(stream)) != 0;
  }

  /** mUserMutableStreams: calls are not muted from the volume panel. */
  static boolean isMutableByUi(int stream) {
    return valid(stream) != VOICE_CALL && isAffectedByMute(stream);
  }

  synchronized boolean isAffectedByRinger(int stream) {
    ensureReady();
    return (affectedByRinger & 1 << valid(stream)) != 0;
  }

  synchronized int aliasOf(int stream) {
    ensureReady();
    return alias[valid(stream)];
  }

  /** The stream the volume keys change (getActiveStreamType); sStreamOverrideDelayMs is 0. */
  int activeStream(int suggested) {
    ensureReady();
    if (mode == 2 || mode == 3 || isStreamActive(VOICE_CALL)) return VOICE_CALL;  // MODE_IN_CALL, MODE_IN_COMMUNICATION
    if (mode == 7 || isStreamActive(ASSISTANT)) return ASSISTANT;  // MODE_ASSISTANT_CONVERSATION
    boolean byDefault = suggested == USE_DEFAULT_STREAM_TYPE;
    if (voice && byDefault && isStreamActive(RING)) return RING;
    if (isStreamActive(NOTIFICATION)) return NOTIFICATION;
    if (isStreamActive(RING)) return RING;
    return byDefault ? MUSIC : suggested == BLUETOOTH_SCO ? VOICE_CALL : suggested;
  }

  // --- who may what ---

  boolean granted(String permission, int uid) {
    return uid == 0 || uid == 1000 || packages.checkUidPermission("android.permission." + permission, uid) == 0;
  }

  boolean mayChangeSettings(int uid) {
    return granted("MODIFY_AUDIO_SETTINGS", uid) || granted("MODIFY_AUDIO_SETTINGS_PRIVILEGED", uid);
  }

  private static boolean allowed(int op, int uid, String packageName) {
    return ((AppOpsService) ServiceManager.getService("appops")).noteMode(op, uid, packageName) == 0;
  }

  private static void warn(String message) {
    System.err.println("W/AudioService: " + message);
  }

  /**
   * HardeningEnforcer.blockVolumeMethod: an application that may not control the sound now (the package is not the
   * caller's, or its app op says so) is ignored, save for the exemptions of the system's and of the older ones.
   */
  boolean blocked(String method, String packageName, int uid) {
    if (packageName == null || packageName.isEmpty()) {
      String[] own = packages.getPackagesForUid(uid);
      packageName = own == null || own.length == 0 ? "[" + uid + "]" : own[0];
    }
    boolean partial = !allowed(OP_CONTROL_AUDIO_PARTIAL, uid, packageName);
    if (!partial && allowed(OP_CONTROL_AUDIO, uid, packageName)) return false;
    if (granted("MODIFY_AUDIO_SETTINGS_PRIVILEGED", uid) || granted("MODIFY_AUDIO_ROUTING", uid) || granted("MODIFY_PHONE_STATE", uid)
        || uid < 10000) {
      return false;
    }
    ApplicationInfo info = packages.getApplicationInfo(packageName, 0, 0);
    boolean exempt = granted("USE_EXACT_ALARM", uid) || (info != null && info.targetSdkVersion < CINNAMON_BUN);
    if (exempt && !partial) return false;
    warn("AudioHardening volume control for api " + method + " ignored for " + packageName + " (" + uid + ")");
    return true;
  }

  private boolean mayChangeAssistant(int uid) {
    return granted("MODIFY_AUDIO_ROUTING", uid) || granted("MODIFY_AUDIO_SETTINGS_PRIVILEGED", uid) || granted("MANAGE_ASSISTANT_AUDIO", uid);
  }

  /** wouldToggleZenMode: into or out of silence takes the access to "do not disturb", since Android 7. */
  private void enforcePolicyAccess(int newMode, String packageName) {
    if ((ringerModeExternal == SILENT) == (newMode == SILENT)) return;
    ApplicationInfo info = packages.getApplicationInfo(packageName, 0, 0);
    if (info != null && info.targetSdkVersion < N) return;
    if (!((NotificationService) ServiceManager.getService("notification")).isNotificationPolicyAccessGrantedForPackage(packageName)) {
      throw new SecurityException("Not allowed to change Do Not Disturb state");
    }
  }

  // --- changing a volume ---

  /** setStreamVolumeWithAttributionInt, for the caller. */
  void setByCaller(int stream, int index, int flags, String packageName) {
    int uid = Binder.getCallingUid();
    if (stream == BLUETOOTH_SCO) stream = VOICE_CALL;
    if (stream == ACCESSIBILITY && !granted("CHANGE_ACCESSIBILITY_VOLUME", uid)) {
      warn("Trying to call setStreamVolume() for a11y without CHANGE_ACCESSIBILITY_VOLUME  callingPackage=" + packageName);
      return;
    }
    if (stream == VOICE_CALL && index == 0 && !granted("MODIFY_PHONE_STATE", uid)) {
      warn("Trying to call setStreamVolume() for STREAM_VOICE_CALL and index 0 without MODIFY_PHONE_STATE  callingPackage=" + packageName);
      return;
    }
    if (stream == ASSISTANT && !mayChangeAssistant(uid)) {
      warn("Trying to call setStreamVolume() for STREAM_ASSISTANT without MODIFY_AUDIO_ROUTING, MODIFY_AUDIO_SETTINGS_PRIVILEGED or"
          + " MANAGE_ASSISTANT_AUDIO from callingPackage=" + packageName);
      return;
    }
    set(stream, index, flags, packageName, uid);
  }

  /** setStreamVolume. */
  void set(int stream, int index, int flags, String packageName, int uid) {
    ensureReady();
    stream = valid(stream);
    // No device of this one handles an absolute volume.
    if ((flags & (FLAG_BLUETOOTH_ABS_VOLUME | FLAG_ABSOLUTE_VOLUME)) != 0) return;
    int to;
    synchronized (this) {
      to = alias[stream];
    }
    if (!allowed(STREAM_VOLUME_OPS[to], uid, packageName)) return;
    boolean ringer = (flags & FLAG_ALLOW_RINGER_MODES) != 0 || to == RING;
    if (ringer) enforcePolicyAccess(RINGER_MODE_OF_A_VOLUME, packageName);
    synchronized (this) {
      index = rescaleIndex(index * 10, stream, to);
      if (ringer) setRingerMode(RINGER_MODE_OF_A_VOLUME, "AS.AudioService.onSetStreamVolume", false);
      StreamState state = streams[to];
      if (state.setIndex(index)) state.applyAndPersist();
      muteAliasStreams(to, index == 0);
    }
  }

  /** getNewRingerMode: without a vibrator, VolumePolicy.volumeDownToEnterSilent is false: a volume of 0 is not silence. */
  private static final int RINGER_MODE_OF_A_VOLUME = NORMAL;

  private void muteAliasStreams(int to, boolean state) {
    for (StreamState s : streams) {
      if (s != null && alias[s.stream] == to && s.isMutable()) s.mute(state);
    }
  }

  /** adjustStreamVolumeWithAttribution, for the caller. */
  void adjustByCaller(int stream, int direction, int flags, String packageName) {
    int uid = Binder.getCallingUid();
    if (stream == ACCESSIBILITY && !granted("CHANGE_ACCESSIBILITY_VOLUME", uid)) {
      warn("Trying to call adjustStreamVolume() for a11y without CHANGE_ACCESSIBILITY_VOLUME / callingPackage=" + packageName);
      return;
    }
    adjust(stream, direction, flags, packageName, uid);
  }

  /** adjustStreamVolume. */
  void adjust(int stream, int direction, int flags, String packageName, int uid) {
    ensureReady();
    ensureValidDirection(direction);
    stream = valid(stream);
    boolean mute = isMuteAdjust(direction);
    if (mute && !isAffectedByMute(stream)) return;
    if (mute && stream == VOICE_CALL && !granted("MODIFY_PHONE_STATE", uid)) {
      warn("MODIFY_PHONE_STATE Permission Denial: adjustStreamVolume from uid=" + uid);
      return;
    }
    if (stream == ASSISTANT && !mayChangeAssistant(uid)) {
      warn("Permission Denial: adjustStreamVolume from uid=" + uid
          + " requires permission MODIFY_AUDIO_ROUTING, MODIFY_AUDIO_SETTINGS_PRIVILEGED or MANAGE_ASSISTANT_AUDIO");
      return;
    }
    if ((flags & (FLAG_BLUETOOTH_ABS_VOLUME | FLAG_ABSOLUTE_VOLUME)) != 0) return;
    int to;
    synchronized (this) {
      to = alias[stream];
    }
    if (!allowed(STREAM_VOLUME_OPS[to], uid, packageName)) return;
    boolean ringer = (flags & FLAG_ALLOW_RINGER_MODES) != 0 || to == RING;
    synchronized (this) {
      StreamState state = streams[to];
      if (ringer) {
        // checkForRingerModeChange: VolumePolicy.DEFAULT lets no key into silence nor out of it, and the ringer mode stays.
        if (ringerMode != NORMAL) return;
      } else if ((mutedByRinger & 1 << to) != 0 && state.muted
          && (direction == ADJUST_TOGGLE_MUTE || direction == ADJUST_UNMUTE || direction == ADJUST_RAISE)) {
        return;
      }
      if (direction == ADJUST_SAME) return;
      if (mute) {
        muteAliasStreams(to, direction == ADJUST_TOGGLE_MUTE ? !state.muted : direction == ADJUST_MUTE);
        return;
      }
      int step = rescaleStep((int) (10 * state.stepFactor), stream, to);
      if (state.setIndex(state.index() + direction * step) || state.muted) {
        if (state.muted && direction == ADJUST_RAISE) muteAliasStreams(to, false);
        state.applyAndPersist();
      }
    }
  }

  /** adjustSuggestedStreamVolume: the stream that is heard, else the suggested one. */
  void adjustSuggested(int direction, int suggested, int flags, String packageName, int uid) {
    adjust(activeStream(suggested), direction, flags, packageName, uid);
  }

  // --- volume groups ---

  @SuppressWarnings("unchecked")
  static List<AudioVolumeGroup> groups() {
    return (List<AudioVolumeGroup>) Reflect.callStatic(AudioVolumeGroup.class, "getAudioVolumeGroups");
  }

  /** The stream of a group; -1 when there is no such group (sVolumeGroupStates). */
  static int streamOfGroup(int groupId) {
    for (AudioVolumeGroup group : groups()) {
      if (group.getId() != groupId) continue;
      for (int s : group.getLegacyStreamTypes()) if (s >= 0 && s < STREAMS && s != BLUETOOTH_SCO) return s;
    }
    return -1;
  }

  /** adjustVolumeGroupVolume: through its stream when both are muted together, else by one step of the group. */
  void adjustGroup(int groupId, int direction, int flags, String packageName) {
    ensureValidDirection(direction);
    int stream = streamOfGroup(groupId);
    if (stream == -1) {
      warn(": no volume group found for id " + groupId);
      return;
    }
    ensureReady();
    StreamState state = streams[stream];
    if (state.isMutable()) {
      if (!blocked("adjustStreamVolume", packageName, Binder.getCallingUid())) adjustByCaller(stream, direction, flags, packageName);
      return;
    }
    if (isMuteAdjust(direction) || direction == ADJUST_SAME) return;
    synchronized (this) {
      if (state.setIndex(state.index() + direction * 10)) state.applyAndPersist();
    }
  }

  // --- ringer mode ---

  static boolean isValidRingerMode(int ringerMode) {
    return ringerMode >= SILENT && ringerMode <= NORMAL;
  }

  synchronized int ringerMode(boolean external) {
    ensureReady();
    return external ? ringerModeExternal : ringerMode;
  }

  void setRingerModeExternal(int newMode, String caller) {
    ensureReady();
    enforcePolicyAccess(newMode, caller);
    setRingerMode(newMode, caller, true);
  }

  /** setRingerMode; the delegate of the notification service lets an external change through as it is. */
  synchronized void setRingerMode(int newMode, String caller, boolean external) {
    ensureReady();
    if (caller == null || caller.isEmpty()) throw new IllegalArgumentException("Bad caller: " + caller);
    if (!isValidRingerMode(newMode)) throw new IllegalArgumentException("Bad ringer mode " + newMode);
    if (newMode == VIBRATE) newMode = SILENT;  // no vibrator
    boolean changedExternal = newMode != ringerModeExternal, changed = newMode != ringerMode;
    if (external && changedExternal) {
      ringerModeExternal = newMode;
      broadcastRingerMode("android.media.RINGER_MODE_CHANGED", newMode);
    }
    if (changed) {
      ringerMode = newMode;
      updateMuteFromRingerMode();
      later(persistRingerMode);
      broadcastRingerMode("android.media.INTERNAL_RINGER_MODE_CHANGED_ACTION", newMode);
    }
    if (!external && changedExternal) {
      ringerModeExternal = newMode;
      broadcastRingerMode("android.media.RINGER_MODE_CHANGED", newMode);
    }
  }

  private final Runnable persistRingerMode = () -> Settings.Global.putInt(resolver(), "mode_ringer", ringerMode(false));

  private void broadcastRingerMode(String action, int ringer) {
    Intent intent = new Intent(action);
    intent.putExtra("android.media.EXTRA_RINGER_MODE", ringer);
    intent.addFlags(FLAG_RECEIVER_REPLACE_PENDING);
    broadcast(intent, true);
  }

  /** updateStreamMuteFromRingerMode; a ringer that comes back is heard: at least one step. */
  private void updateMuteFromRingerMode() {
    for (int s = STREAMS - 1; s >= 0; s--) {
      StreamState state = streams[s];
      if (state == null) continue;
      boolean muted = (mutedByRinger & 1 << s) != 0;
      boolean mute = ringerMode != NORMAL && (affectedByRinger & 1 << s) != 0;
      if (muted == mute) continue;
      if (mute) {
        mutedByRinger |= 1 << s;
        state.mute(true);
        continue;
      }
      if (alias[s] == RING || alias[s] == NOTIFICATION) {
        if (state.byDefault == 0) state.byDefault = 10;
        if (state.speaker == 0) state.setIndex(10);
        if (s != SYSTEM_ENFORCED) later(state.persist);
      }
      mutedByRinger &= ~(1 << s);
      state.mute(false);
    }
  }

  private void updateDtmfAffected() {
    if (alias[DTMF] == RING) {
      affectedByRinger |= 1 << DTMF;
    } else {
      affectedByRinger &= ~(1 << DTMF);
    }
  }

  /** onUpdateAudioMode: in a call the keypad tones follow the call's volume (updateStreamVolumeAlias). */
  void onModeChanged(int newMode) {
    mode = newMode;
    synchronized (this) {
      ensureReady();
      boolean call = newMode == 2 || newMode == 3;
      if (call == voiceMode) return;
      voiceMode = call;
      alias[DTMF] = call ? VOICE_CALL : voice ? RING : MUSIC;
      updateDtmfAffected();
      streams[DTMF].follow(streams[alias[DTMF]]);
      updateMuteFromRingerMode();
      streams[DTMF].applyAll();
    }
  }
}
