package aa.host.services;

import android.content.AttributionSourceState;
import android.media.AudioFormat;
import android.media.GetInputForAttrResponse;
import android.media.IAudioPolicyService;
import android.media.audio.common.AudioAttributes;
import android.media.audio.common.AudioConfigBase;
import android.os.Binder;
import android.os.IBinder;
import android.os.SystemClock;
import com.android.internal.app.IAppOpsCallback;
import java.util.HashMap;
import java.util.LinkedHashMap;
import java.util.Map;

/**
 * The "media.audio_policy" service, for the recordings: AudioPolicyInterfaceImpl, AudioPolicyService::updateUidStates_l and
 * OpRecordAudioMonitor (android-17.0.0_r1). It gives the microphone to who holds RECORD_AUDIO, starts and finishes the
 * operation of that permission with each recording, and says which recordings hear silence: those of an application that
 * has left the screen without a foreground service of type microphone (ForegroundUids, through the mode of the operation),
 * and, of several applications, all but the last in front, or the one whose capture is private. Silence is said to the
 * mixers by a memory the processes share (audio_capture.h).
 *
 * <p>The device has a microphone and nothing else to record from: no radio, no call, no mix of what it plays. Nor has it an
 * assistant, an accessibility service that listens, or a switch of the sensors' privacy, which updateUidStates_l also
 * looks at.
 */
public final class AudioPolicyService extends IAudioPolicyService.Stub {
  private static final String RECORD_AUDIO = "android.permission.RECORD_AUDIO";
  /** android.media.audio.common.AudioSource. */
  private static final int DEFAULT = 0, MIC = 1, CAMCORDER = 5, VOICE_RECOGNITION = 6, VOICE_COMMUNICATION = 7, UNPROCESSED = 9,
      VOICE_PERFORMANCE = 10, HOTWORD = 1999, ULTRASOUND = 2000;
  /** AudioAttributes.FLAG_HW_HOTWORD, FLAG_CAPTURE_PRIVATE. */
  private static final int FLAG_HOTWORD = 1 << 5, FLAG_CAPTURE_PRIVATE = 1 << 13;
  /** AppOpsManager.OP_RECORD_AUDIO, OP_RECORD_AUDIO_HOTWORD, WATCH_FOREGROUND_CHANGES. */
  private static final int OP_RECORD_AUDIO = 27, OP_RECORD_AUDIO_HOTWORD = 102, WATCH_FOREGROUND_CHANGES = 1;
  /** AudioSystem.MODE_IN_CALL, MODE_IN_COMMUNICATION. */
  private static final int IN_CALL = 2, IN_COMMUNICATION = 3;
  /** AUDIO_UNIQUE_ID_USE_INPUT's first; the ports of the microphone and of what links it to the recordings (audio_input.h). */
  private static final int INPUT = 14, MICROPHONE = 2, PATCH = 12;
  /** ActivityManagerConstants.BACKGROUND_SETTLE_TIME: an application in the background that long is idle. */
  private static final long IDLE_MS = 60_000;
  /** AudioPolicyService::app_state_t. */
  private static final int IDLE = 0, FOREGROUND = 1, TOP = 2;

  /** AudioRecordClient, and its OpRecordAudioMonitor. */
  private static final class Client {
    int port, recorder, session, source, flags;
    AttributionSourceState attribution;
    AudioConfigBase config;
    /** checkRecordingInternal's appOpsToken: what the started operation is counted on. */
    final IBinder operation = new Binder();
    boolean active;
    boolean silenced = true;  // until it starts, as nativeSetRecordSilenced has it
    boolean hasOp = true;
    boolean bypass;  // canBypassConcurrentPolicy
    long startedAt;
    IBinder.DeathRecipient death;
    IAppOpsCallback modes;

    int uid() {
      return attribution.uid;
    }
  }

  private static AudioPolicyService instance;

  private final PackageService packages;
  private final AppOpsService ops;
  private final PermissionCheckerService checker;
  private final AudioService audio;
  private final Map<Integer, Client> clients = new LinkedHashMap<>();
  /** Since when the uids with nothing in front have been so. */
  private final Map<Integer, Long> background = new HashMap<>();
  private int lastPort = MICROPHONE;
  private int phoneState;
  private int phoneOwner;

  public AudioPolicyService(PackageService packages, AppOpsService ops, PermissionCheckerService checker, AudioService audio) {
    this.packages = packages;
    this.ops = ops;
    this.checker = checker;
    this.audio = audio;
    instance = this;
    ForegroundUids.listen(uid -> refresh());
  }

  private static native boolean nativeSetRecordSilenced(int port, boolean silenced);

  private static native void nativeForgetRecord(int port);

  private static native boolean nativeMicrophonePresent();

  /** Whether the host has one. */
  static boolean hasMicrophone() {
    return nativeMicrophonePresent();
  }

  /** AudioPolicyService::setPhoneState. */
  static void phoneStateChanged(int state, int uid) {
    AudioPolicyService policy = instance;
    if (policy == null) return;
    synchronized (policy.clients) {
      policy.phoneState = state;
      policy.phoneOwner = uid;
    }
    policy.refresh();
  }

  private boolean holds(String permission, int uid) {
    return uid == 0 || uid % 100000 == 1000 || packages.checkUidPermission(permission, uid) == 0;
  }

  private void enforce(String permission, int uid, int source) {
    if (!holds(permission, uid)) {
      throw new SecurityException("getInputForAttr: uid " + uid + " missing perms for source " + source + ": " + permission);
    }
  }

  /** getDeviceForInputSource: whether the source is the microphone's; the others have no device here. */
  private static boolean takesMicrophone(int source) {
    switch (source) {
      case MIC:
      case CAMCORDER:
      case VOICE_RECOGNITION:
      case VOICE_COMMUNICATION:
      case UNPROCESSED:
      case VOICE_PERFORMANCE:
      case HOTWORD:
      case ULTRASOUND:
        return hasMicrophone();
      default:
        return false;
    }
  }

  /**
   * AttributionAndPermissionUtils.validateAttributionFromContextOrTrustedCaller: the caller's own uid, unless it is the
   * system, and a package of that uid.
   */
  private AttributionSourceState validated(AttributionSourceState s) {
    int uid = Binder.getCallingUid();
    if (uid != 0 && uid % 100000 != 1000) {
      s.uid = uid;
      s.pid = Binder.getCallingPid();
    }
    String[] names = packages.getPackagesForUid(s.uid);
    if (names == null || names.length == 0) return s;
    if (s.packageName == null || s.packageName.isEmpty() || !java.util.Arrays.asList(names).contains(s.packageName)) {
      s.packageName = names[0];
    }
    return s;
  }

  /** getHighestTargetSdkForUid: before Android 14, a recording goes on when its application leaves the screen. */
  private boolean recordsInBackground(int uid) {
    int sdk = -1;
    String[] names = packages.getPackagesForUid(uid);
    if (names != null) {
      for (String name : names) {
        android.content.pm.ApplicationInfo info = packages.getApplicationInfo(name, 0, uid / 100000);
        if (info != null) sdk = Math.max(sdk, info.targetSdkVersion);
      }
    }
    return sdk >= 0 && sdk < 34;
  }

  @Override
  public GetInputForAttrResponse getInputForAttr(AudioAttributes attr, int input, int riid, int session,
      AttributionSourceState attributionSource, AudioConfigBase config, int flags, int selectedDeviceId) {
    int source = attr.source == DEFAULT ? MIC : attr.source;
    if (!takesMicrophone(source)) {
      throw new IllegalArgumentException("getInputForAttr could not find device for source " + source);
    }
    Client c = new Client();
    c.attribution = validated(attributionSource);
    int uid = c.uid();
    // checkPermissionForInput.
    if (source == HOTWORD || (attr.flags & FLAG_HOTWORD) != 0) enforce("android.permission.CAPTURE_AUDIO_HOTWORD", uid, source);
    if (source == ULTRASOUND) enforce("android.permission.ACCESS_ULTRASOUND", uid, source);
    enforce(RECORD_AUDIO, uid, source);
    c.source = source;
    c.flags = attr.flags;
    c.session = session;
    c.recorder = riid;
    c.config = config;
    c.bypass = holds("android.permission.CAPTURE_AUDIO_OUTPUT", uid)
        || holds("android.permission.BYPASS_CONCURRENT_RECORD_AUDIO_RESTRICTION", uid);
    synchronized (clients) {
      c.port = ++lastPort;
      clients.put(c.port, c);
    }
    c.death = () -> releaseInput(c.port);
    try {
      c.attribution.token.linkToDeath(c.death, 0);
    } catch (Exception e) {  // its process is already dead
      releaseInput(c.port);
      throw new IllegalStateException("getInputForAttr: the client is dead");
    }
    if (uid != 0) watch(c, recordsInBackground(uid));
    GetInputForAttrResponse out = new GetInputForAttrResponse();
    out.input = INPUT;
    out.selectedDeviceId = MICROPHONE;
    out.portId = c.port;
    out.config = config;
    out.source = source;
    return out;
  }

  // --- the operation ---

  private static int operationOf(int source) {
    return source == HOTWORD ? OP_RECORD_AUDIO_HOTWORD : OP_RECORD_AUDIO;
  }

  /** OpRecordAudioMonitor::onFirstRef. */
  private void watch(Client c, boolean ignoresForeground) {
    int op = operationOf(c.source);
    c.modes = new IAppOpsCallback.Stub() {
      @Override
      public void opChanged(int changed, int uid, String packageName, String persistentDeviceId) {
        if (changed != op) return;
        checkOp(c);
        refresh();
      }
    };
    checkOp(c);
    int flags = ignoresForeground ? 0 : WATCH_FOREGROUND_CHANGES;
    for (AttributionSourceState s = c.attribution; s != null; s = next(s)) {
      ops.startWatchingModeWithFlags(op, s.packageName, flags, c.modes);
      if (op != OP_RECORD_AUDIO) ops.startWatchingModeWithFlags(OP_RECORD_AUDIO, s.packageName, flags, c.modes);
    }
  }

  private static AttributionSourceState next(AttributionSourceState s) {
    return s.next != null && s.next.length > 0 ? s.next[0] : null;
  }

  private void checkOp(Client c) {
    int op = operationOf(c.source);
    boolean has = true;
    for (AttributionSourceState s = c.attribution; s != null; s = next(s)) {
      has &= ops.checkOperation(op, s.uid, s.packageName) == AppOpsService.MODE_ALLOWED
          && ops.checkOperation(OP_RECORD_AUDIO, s.uid, s.packageName) == AppOpsService.MODE_ALLOWED;
    }
    synchronized (clients) {
      c.hasOp = has;
    }
  }

  /** resolveAttributionSource: the client behind the audio server, which hands the data on. */
  private AttributionSourceState chain(Client c) {
    AttributionSourceState server = new AttributionSourceState();
    server.uid = 1041;  // Process.AUDIOSERVER_UID
    server.pid = android.os.Process.myPid();
    server.token = c.operation;
    server.next = new AttributionSourceState[] {c.attribution};
    return server;
  }

  /** checkRecordingInternal(start): looked at first, then started, or only noted when it is refused. */
  private int startRecording(Client c, String message) {
    if (c.uid() == 0 || c.uid() == 1000) return PermissionCheckerService.PERMISSION_GRANTED;
    int op = operationOf(c.source);
    AttributionSourceState chain = chain(c);
    int permitted = checker.checkPermission(RECORD_AUDIO, chain, message, false, false, true, op);
    if (permitted == PermissionCheckerService.PERMISSION_GRANTED) {
      return checker.checkPermission(RECORD_AUDIO, chain, message, true, true, true, op);
    }
    checker.checkPermission(RECORD_AUDIO, chain, message, true, false, true, op);
    return permitted;
  }

  private void finishRecording(Client c) {
    if (c.uid() == 0 || c.uid() == 1000) return;
    checker.finishDataDelivery(operationOf(c.source), chain(c), true);
  }

  // --- starting and stopping ---

  @Override
  public void startInput(int portId) {
    synchronized (clients) {
      Client c = clients.get(portId);
      if (c == null) throw new IllegalStateException("startInput: no input " + portId);
      int permitted = startRecording(c, "Audio recording on session " + c.session);
      if (permitted == PermissionCheckerService.PERMISSION_HARD_DENIED) {
        throw new SecurityException("startInput permission denied: recording not allowed for uid " + c.uid());
      }
      if (c.active) {
        finishRecording(c);
        throw new IllegalStateException("startInput: input " + portId + " is already active");
      }
      boolean granted = permitted == PermissionCheckerService.PERMISSION_GRANTED;
      setState(c, granted ? TOP : IDLE);
      if (granted && c.silenced) finishRecording(c);  // no more recording can be heard
      c.active = true;
      c.startedAt = SystemClock.elapsedRealtimeNanos();
      updateStates();
      tell(c);
    }
  }

  @Override
  public void stopInput(int portId) {
    synchronized (clients) {
      Client c = clients.get(portId);
      if (c == null) throw new IllegalStateException("stopInput: no input " + portId);
      if (!c.active) return;
      deactivate(c);
    }
  }

  private void deactivate(Client c) {
    c.active = false;
    c.startedAt = 0;
    updateStates();
    if (!c.silenced) finishRecording(c);
  }

  /** Also when the client dies. */
  @Override
  public void releaseInput(int portId) {
    Client c;
    synchronized (clients) {
      c = clients.get(portId);
      if (c == null) return;
      if (c.active) deactivate(c);
      clients.remove(portId);
      nativeForgetRecord(portId);
    }
    c.attribution.token.unlinkToDeath(c.death, 0);
    if (c.modes != null) ops.stopWatchingMode(c.modes);
  }

  @Override
  public boolean isSourceActive(int source) {
    synchronized (clients) {
      for (Client c : clients.values()) {
        if (c.active && (c.source == source || source == VOICE_RECOGNITION && c.source == HOTWORD)) return true;
      }
    }
    return false;
  }

  // --- who hears silence ---

  /** UidPolicy::getUidState, apmStatFromAmState. */
  private int stateOf(int uid) {
    if (ForegroundUids.top(uid)) {
      background.remove(uid);
      return TOP;
    }
    if (ForegroundUids.of(uid) != 0) {
      background.remove(uid);
      return FOREGROUND;
    }
    long now = SystemClock.elapsedRealtime();
    Long since = background.putIfAbsent(uid, now);
    if (since == null) {
      SystemBackground.handler().postDelayed(this::refresh, IDLE_MS + 1);
      return FOREGROUND;
    }
    return now - since >= IDLE_MS ? IDLE : FOREGROUND;
  }

  private void refresh() {
    synchronized (clients) {
      updateStates();
    }
  }

  private static Client later(Client a, Client b) {
    return a == null || b.startedAt > a.startedAt ? b : a;
  }

  /** updateUidStates_l. */
  private void updateStates() {
    Client top = null, latest = null, topPrivate = null, latestPrivate = null;
    boolean privateActive = false, onlyHotword = true, ownerRecords = false;
    for (Client c : clients.values()) {
      if (!c.active) continue;
      int state = stateOf(c.uid());
      if (state == IDLE) continue;
      boolean isPrivate = (c.flags & FLAG_CAPTURE_PRIVATE) != 0;
      if (state == TOP) {
        if (isPrivate) {
          topPrivate = later(topPrivate, c);
        } else {
          top = later(top, c);
        }
      }
      // The one that waits for a word does not hide the others.
      if (c.source != HOTWORD) {
        onlyHotword = false;
        if (isPrivate) {
          boolean inCommunication = phoneState == IN_COMMUNICATION;
          if (latestPrivate == null || !inCommunication || latestPrivate.uid() != phoneOwner) {
            latestPrivate = inCommunication && c.uid() == phoneOwner ? c : later(latestPrivate, c);
          }
          privateActive = true;
        } else {
          latest = later(latest, c);
        }
      }
      ownerRecords |= c.uid() == phoneOwner;
    }
    if (top == null) top = latest;
    if (topPrivate == null || latestPrivate != null && phoneState == IN_COMMUNICATION && latestPrivate.uid() == phoneOwner) {
      topPrivate = latestPrivate;
    }
    if (top != null && topPrivate != null && !top.bypass) top = null;

    for (Client c : clients.values()) {
      if (!c.active) continue;
      boolean isTop = top != null && c.uid() == top.uid();
      boolean isTopPrivate = topPrivate != null && c.uid() == topPrivate.uid();
      boolean inCall = phoneState == IN_CALL && !c.bypass;
      boolean inCommunication = phoneState == IN_COMMUNICATION && !(c.bypass || !ownerRecords || c.uid() == phoneOwner);
      boolean mayInCall = !inCall && !inCommunication;
      boolean allowed = (isTop || isTopPrivate) && (!privateActive || isTopPrivate || c.bypass) && mayInCall;
      if (c.source == HOTWORD) allowed |= onlyHotword && mayInCall;
      setState(c, allowed && c.hasOp ? stateOf(c.uid()) : IDLE);
    }
  }

  /** setAppState_l: silent when idle; the operation lasts while the recording hears something. */
  private void setState(Client c, int state) {
    boolean silenced = state == IDLE;
    if (c.silenced == silenced) return;
    if (c.active) {
      if (silenced) {
        finishRecording(c);
      } else if (startRecording(c, "Audio recording un-silenced on session " + c.session)
          != PermissionCheckerService.PERMISSION_GRANTED) {
        return;
      }
    }
    if (!nativeSetRecordSilenced(c.port, silenced)) {
      if (c.active) finishRecording(c);
      return;
    }
    c.silenced = silenced;
    if (c.active) tell(c);
  }

  /** updateClientRecordingConfiguration(RECORD_CONFIG_EVENT_UPDATE). */
  private void tell(Client c) {
    AudioFormat.Builder client = new AudioFormat.Builder().setEncoding(encodingOf(c.config.format.pcm))
        .setSampleRate(c.config.sampleRate);
    boolean indexed = c.config.channelMask.getTag() == 2;  // AudioChannelLayout.indexMask
    client = indexed ? client.setChannelIndexMask(c.config.channelMask.getIndexMask())
        : client.setChannelMask(channelsOf(c.config.channelMask.getLayoutMask()));
    AudioFormat device = new AudioFormat.Builder().setEncoding(2).setSampleRate(48000).setChannelMask(16).build();
    audio.recordings.update(c.recorder, c.uid(), c.session, c.source, client.build(), device, PATCH, c.port, c.silenced, c.source);
  }

  /** PcmType to AudioFormat.ENCODING_*. */
  private static int encodingOf(byte pcm) {
    return pcm == 0 ? 3 : pcm == 2 ? 22 : pcm == 4 ? 4 : pcm == 5 ? 21 : 2;
  }

  /** The layouts of aa.host.AudioInput.layout, back to AudioFormat.CHANNEL_IN_*. */
  private static int channelsOf(int layout) {
    return layout == 1 ? 16 : layout == 3 ? 12 : layout == 260 ? 48 : layout;
  }
}
