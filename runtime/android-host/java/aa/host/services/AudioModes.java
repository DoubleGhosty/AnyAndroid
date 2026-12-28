package aa.host.services;

import aa.host.Reflect;
import android.media.IAudioModeDispatcher;
import android.os.Binder;
import android.os.IBinder;
import android.os.RemoteCallbackList;
import java.util.ArrayList;
import java.util.List;
import java.util.function.IntPredicate;

/**
 * The audio mode of AudioService (Android 17: SetModeDeathHandler, setMode, onUpdateAudioMode): one request per process,
 * forgotten when it dies; the mode is that of a privileged one first, else of the last active one. The loudspeaker asked
 * for a call goes with it (RouteSelectionStack): the device has no earpiece, the sound comes from its speaker either way.
 *
 * Not done: a request for the speaker does not fall asleep when its application stops playing.
 */
final class AudioModes {
  static final int NORMAL = 0;
  private static final int CURRENT = -1, RINGTONE = 1, IN_CALL = 2, IN_COMMUNICATION = 3, CALL_SCREENING = 4, CALL_REDIRECT = 5,
      COMMUNICATION_REDIRECT = 6, ASSISTANT_CONVERSATION = 7, NUM_MODES = 8;
  private static final int CHECK_MODE_FOR_UID_PERIOD_MS = 6000;

  private final StreamVolumes volumes;
  private final IntPredicate plays;
  private final List<Request> requests = new ArrayList<>();
  private final List<Request> speakerRequests = new ArrayList<>();
  private final RemoteCallbackList<IAudioModeDispatcher> dispatchers = new RemoteCallbackList<>();
  /** mMode: the last one applied. */
  private int applied = NORMAL;
  private Request appliedOwner;

  AudioModes(StreamVolumes volumes, IntPredicate plays) {
    this.volumes = volumes;
    this.plays = plays;
  }

  /** A process that asks for a mode, or for the speaker. */
  private static final class Request {
    final IBinder token;
    final int pid;
    final int uid;
    final boolean privileged;
    int mode;
    long order;
    boolean plays;
    IBinder.DeathRecipient death;

    Request(IBinder token, int pid, int uid, boolean privileged) {
      this.token = token;
      this.pid = pid;
      this.uid = uid;
      this.privileged = privileged;
    }

    boolean isActive() {
      return mode != ASSISTANT_CONVERSATION
          && (privileged || (mode == IN_COMMUNICATION && plays) || mode == RINGTONE || mode == CALL_SCREENING);
    }
  }

  private long order;

  /** getAudioModeOwnerHandler. */
  private Request owner() {
    Request privileged = null, other = null, assistant = null;
    for (Request r : requests) {
      if (r.isActive()) {
        if (r.privileged) {
          if (privileged == null || r.order > privileged.order) privileged = r;
        } else if (other == null || r.order > other.order) {
          other = r;
        }
      } else if (r.mode == ASSISTANT_CONVERSATION && (assistant == null || r.order > assistant.order)) {
        assistant = r;
      }
    }
    return privileged != null ? privileged : other != null ? other : assistant;
  }

  synchronized int mode() {
    Request owner = owner();
    return owner == null ? NORMAL : owner.mode;
  }

  private static void warn(String message) {
    System.err.println("W/AudioService: " + message);
  }

  private static boolean link(Request r) {
    try {
      r.token.linkToDeath(r.death, 0);
      return true;
    } catch (Exception e) {  // its process is already dead
      return false;
    }
  }

  void setMode(int mode, IBinder token) {
    int pid = Binder.getCallingPid();
    int uid = Binder.getCallingUid();
    if (!volumes.mayChangeSettings(uid)) {
      warn("Audio Settings Permission Denial: setMode() from pid=" + pid + ", uid=" + uid);
      return;
    }
    if (mode == ASSISTANT_CONVERSATION && !volumes.granted("MANAGE_ASSISTANT_AUDIO", uid)) {
      warn("Missing Permission MANAGE_ASSISTANT_AUDIO for MODE_ASSISTANT_CONVERSATION: setMode() from pid=" + pid + ", uid=" + uid);
      return;
    }
    if (token == null) {
      warn("setMode() called with null binder");
      return;
    }
    if (mode < CURRENT || mode >= NUM_MODES) {
      warn("setMode() invalid mode: " + mode);
      return;
    }
    if (mode == CURRENT) mode = mode();
    if (mode == CALL_SCREENING) {
      warn("setMode(MODE_CALL_SCREENING) not permitted when call screening is not supported");
      return;
    }
    boolean privileged = volumes.granted("MODIFY_PHONE_STATE", uid);
    if ((mode == IN_CALL || mode == CALL_REDIRECT || mode == COMMUNICATION_REDIRECT) && !privileged) {
      warn("MODIFY_PHONE_STATE Permission Denial: setMode(" + mode + ") from pid=" + pid + ", uid=" + uid);
      return;
    }
    synchronized (this) {
      Request r = null;
      for (Request known : requests) if (known.pid == pid) r = known;
      if (mode == NORMAL) {
        if (r != null) {
          requests.remove(r);
          r.token.unlinkToDeath(r.death, 0);
        }
      } else {
        if (r == null) {
          Request added = new Request(token, pid, uid, privileged);
          added.death = () -> {
            synchronized (this) {
              requests.remove(added);
            }
            update();
          };
          if (!link(added)) return;
          requests.add(added);
          r = added;
        }
        r.mode = mode;
        r.order = ++order;
        if (mode == IN_COMMUNICATION && !privileged) {
          // Active at first, then while its application plays (MSG_CHECK_MODE_FOR_UID).
          Request checked = r;
          r.plays = true;
          volumes.handler().postDelayed(() -> {
            synchronized (this) {
              if (!requests.contains(checked)) return;
              checked.plays = plays.test(checked.uid);
            }
            apply();
          }, CHECK_MODE_FOR_UID_PERIOD_MS);
        }
      }
    }
    update();
  }

  /** updateAudioModeHandlers: the applications that play as in a call; one that stops keeps the mode for a while. */
  void onPlaybackChanged(IntPredicate playsVoice) {
    boolean changed = false, now = false;
    synchronized (this) {
      for (Request r : requests) {
        boolean before = r.isActive();
        r.plays = playsVoice.test(r.uid);
        if (before == r.isActive()) continue;
        changed = true;
        now |= r.isActive() && r == owner();
      }
    }
    if (changed) volumes.handler().postDelayed(this::apply, now ? 0 : CHECK_MODE_FOR_UID_PERIOD_MS);
  }

  private void update() {
    volumes.handler().post(this::apply);
  }

  /** onUpdateAudioMode, on the handler. */
  private void apply() {
    int mode;
    int uid;
    synchronized (this) {
      Request owner = owner();
      mode = owner == null ? NORMAL : owner.mode;
      uid = owner == null ? 0 : owner.uid;
      if (mode == applied && owner == appliedOwner) return;
      applied = mode;
      appliedOwner = owner;
    }
    Reflect.callStatic(Reflect.type("android.media.AudioSystem"), "setPhoneState", mode, uid);
    AudioPolicyService.phoneStateChanged(mode, uid);
    synchronized (dispatchers) {
      int n = dispatchers.beginBroadcast();
      for (int i = 0; i < n; i++) {
        try {
          dispatchers.getBroadcastItem(i).dispatchAudioModeChanged(mode);
        } catch (Exception e) {  // its process died
          warn("dispatchAudioModeChanged: " + e);
        }
      }
      dispatchers.finishBroadcast();
    }
    volumes.onModeChanged(mode);
  }

  void register(IAudioModeDispatcher dispatcher) {
    dispatchers.register(dispatcher, null);
  }

  void unregister(IAudioModeDispatcher dispatcher) {
    dispatchers.unregister(dispatcher);
  }

  /** setSpeakerphoneOn: the request of this uid (the caller's, not the one its AttributionSource names). */
  void setSpeaker(IBinder token, boolean on) {
    int uid = Binder.getCallingUid();
    if (!volumes.mayChangeSettings(uid)) {
      warn("Audio Settings Permission Denial: setSpeakerphoneOn() from pid=" + Binder.getCallingPid() + ", uid=" + uid);
      return;
    }
    if (token == null) return;
    synchronized (this) {
      for (Request r : new ArrayList<>(speakerRequests)) {
        if (r.uid != uid && !r.token.equals(token)) continue;
        speakerRequests.remove(r);
        r.token.unlinkToDeath(r.death, 0);
      }
      if (!on) return;
      Request added = new Request(token, Binder.getCallingPid(), uid, volumes.granted("MODIFY_PHONE_STATE", uid));
      added.death = () -> {
        synchronized (this) {
          speakerRequests.remove(added);
        }
      };
      if (link(added)) speakerRequests.add(added);
    }
  }

  /** RouteSelectionStack.topClient: the request of the mode's owner, or without one the last. */
  synchronized boolean isSpeakerOn() {
    Request owner = owner();
    if (owner == null) return !speakerRequests.isEmpty();
    for (Request r : speakerRequests) if (r.token.equals(owner.token)) return true;
    return false;
  }
}
