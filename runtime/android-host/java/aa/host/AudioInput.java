package aa.host;

import android.content.AttributionSourceState;
import android.media.GetInputForAttrResponse;
import android.media.IAudioPolicyService;
import android.media.IAudioService;
import android.media.audio.common.AudioAttributes;
import android.media.audio.common.AudioChannelLayout;
import android.media.audio.common.AudioConfigBase;
import android.media.audio.common.AudioFormatDescription;
import android.os.Binder;
import android.os.IBinder;
import android.os.Parcel;
import android.os.ServiceManager;

/**
 * What the native recorders of a process say to the system's services: AudioRecord.cpp's calls to the audio policy
 * (createRecord_l through AudioFlinger, startInput, stopInput, releaseInput) and to the recording monitor of AudioService
 * (RecordingActivityTracker), android-17.0.0_r1. Called by audio_input.cpp, in the process of the application.
 */
final class AudioInput {
  /** AudioSystem.PERMISSION_DENIED, INVALID_OPERATION, BAD_VALUE, ERROR. */
  private static final int PERMISSION_DENIED = -4, INVALID_OPERATION = -3, BAD_VALUE = -2, ERROR = -1;
  /** AudioManager.RECORDER_STATE_STARTED, RECORDER_STATE_STOPPED. */
  private static final int STARTED = 0, STOPPED = 1;
  /** The binder whose death tells the monitor and the policy that the process is gone. */
  private static final IBinder TOKEN = new Binder();

  private AudioInput() {}

  private static IAudioPolicyService policy() {
    return IAudioPolicyService.Stub.asInterface(ServiceManager.getService("media.audio_policy"));
  }

  private static IAudioService audio() {
    return IAudioService.Stub.asInterface(ServiceManager.getService("audio"));
  }

  private static AttributionSourceState attribution(Parcel parcel) {
    AttributionSourceState source;
    if (parcel != null) {
      parcel.setDataPosition(0);
      Object creator = Reflect.getStatic(AttributionSourceState.class, "CREATOR");
      source = (AttributionSourceState) Reflect.call(creator, "createFromParcel", parcel);
    } else {
      source = new AttributionSourceState();
      source.uid = android.os.Process.myUid();
      source.pid = android.os.Process.myPid();
      source.next = new AttributionSourceState[0];
    }
    if (source.token == null) source.token = TOKEN;
    return source;
  }

  /** The PCM of AudioFormat.ENCODING_*: legacy2aidl_audio_format_t_AudioFormatDescription. */
  private static AudioFormatDescription format(int encoding) {
    AudioFormatDescription f = new AudioFormatDescription();
    f.type = 1;  // AudioFormatType.PCM
    f.encoding = "";
    f.pcm = (byte) (encoding == 3 ? 0 : encoding == 22 ? 2 : encoding == 4 ? 4 : encoding == 21 ? 5 : 1);  // PcmType
    return f;
  }

  /** The status of a call to the policy that ended so: statusTFromBinderStatus. */
  private static int status(Exception e) {
    if (e instanceof SecurityException) return PERMISSION_DENIED;
    if (e instanceof IllegalStateException) return INVALID_OPERATION;
    return e instanceof IllegalArgumentException ? BAD_VALUE : ERROR;
  }

  /**
   * The input for a new recorder: {its port, its id in the monitor, its device}; {the error} when nothing takes the request
   * or the application may not record.
   */
  static int[] open(Parcel attribution, int source, int flags, int session, int rate, int mask, boolean indexed, int encoding) {
    IAudioPolicyService policy = policy();
    if (policy == null) return new int[] {ERROR};
    int recorder = -1;
    try {
      recorder = audio().trackRecorder(TOKEN);
      AudioAttributes attributes = new AudioAttributes();
      attributes.source = source;
      attributes.flags = flags;
      attributes.tags = new String[0];
      AudioConfigBase config = new AudioConfigBase();
      config.sampleRate = rate;
      config.format = format(encoding);
      config.channelMask = indexed ? AudioChannelLayout.indexMask(mask) : AudioChannelLayout.layoutMask(layout(mask));
      GetInputForAttrResponse input = policy.getInputForAttr(attributes, 0, recorder, session, attribution(attribution), config,
          0, 0);
      return new int[] {input.portId, recorder, input.selectedDeviceId};
    } catch (Exception e) {
      System.err.println("E/AudioRecord: createRecord_l: AudioFlinger could not create record track: " + e);
      if (recorder != -1) audio().releaseRecorder(recorder);
      return new int[] {status(e)};
    }
  }

  /** MediaRecorderClient's preflight checks (recordingAllowed, checkPermission): of the application the parcel names. */
  static boolean allowed(Parcel attribution, String permission) throws Exception {
    int uid = attribution(attribution).uid;
    if (uid == 0 || uid % 100000 == 1000) return true;
    android.content.pm.IPackageManager packages =
        android.content.pm.IPackageManager.Stub.asInterface(ServiceManager.getService("package"));
    return packages != null && packages.checkUidPermission(permission, uid) == 0;
  }

  /** AudioFormat.CHANNEL_IN_* as an AudioChannelLayout: front left and right, front center for a single microphone. */
  private static int layout(int mask) {
    switch (mask) {
      case 16: return 1;             // CHANNEL_IN_MONO, LAYOUT_MONO
      case 12: return 3;             // CHANNEL_IN_STEREO, LAYOUT_STEREO
      case 48: return 260;           // CHANNEL_IN_FRONT_BACK, LAYOUT_FRONT_BACK
      case 6291468: return 786435;   // CHANNEL_IN_2POINT0POINT2, LAYOUT_2POINT0POINT2
      case 7340044: return 786443;   // CHANNEL_IN_2POINT1POINT2, LAYOUT_2POINT1POINT2
      case 6553612: return 786439;   // CHANNEL_IN_3POINT0POINT2, LAYOUT_3POINT0POINT2
      case 7602188: return 786447;   // CHANNEL_IN_3POINT1POINT2, LAYOUT_3POINT1POINT2
      case 1507340: return 63;       // CHANNEL_IN_5POINT1, LAYOUT_5POINT1
      default: return mask;
    }
  }

  /** AudioSystem::startInput: 0, or the error of AudioRecord.startRecording. */
  static int start(int port) {
    try {
      policy().startInput(port);
      return 0;
    } catch (Exception e) {
      return status(e);
    }
  }

  static void started(int port, int recorder) {
    audio().recorderEvent(recorder, STARTED);
  }

  static void stop(int port, int recorder) throws Exception {
    policy().stopInput(port);
    audio().recorderEvent(recorder, STOPPED);
  }

  static void release(int port, int recorder) throws Exception {
    policy().releaseInput(port);
    audio().releaseRecorder(recorder);
  }

  static boolean isSourceActive(int source) throws Exception {
    IAudioPolicyService policy = policy();
    return policy != null && policy.isSourceActive(source);
  }
}
