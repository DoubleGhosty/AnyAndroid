package aa.host.services;

import android.app.PendingIntent;
import android.content.ComponentName;
import android.content.Intent;
import android.content.pm.ParceledListSlice;
import android.media.AudioAttributes;
import android.media.MediaMetadata;
import android.media.Rating;
import android.media.session.ISession;
import android.media.session.ISessionCallback;
import android.media.session.ISessionController;
import android.media.session.ISessionControllerCallback;
import android.media.session.MediaController;
import android.media.session.MediaSession;
import android.media.session.ParcelableListBinder;
import android.media.session.PlaybackState;
import android.net.Uri;
import android.os.Binder;
import android.os.Bundle;
import android.os.Handler;
import android.os.IBinder;
import android.os.ResultReceiver;
import android.os.SystemClock;
import android.view.KeyEvent;
import java.util.ArrayList;
import java.util.List;
import java.util.concurrent.CopyOnWriteArrayList;

/**
 * A media session (MediaSessionRecord of Android 17): what its application publishes ({@link Session}: state, metadata,
 * queue, extras), what the controllers read and are told of ({@link Controller}, on the handler of the service), and
 * their orders, given to the application's callback.
 *
 * Not done: pictures of the metadata are not checked against the application's grants
 * (sanitizeMediaMetadata).
 */
final class MediaSessionRecord {
  /** PlaybackInfo.PLAYBACK_TYPE_LOCAL and _REMOTE, VolumeProvider.VOLUME_CONTROL_FIXED and _ABSOLUTE. */
  private static final int PLAYBACK_TYPE_LOCAL = 1;
  private static final int PLAYBACK_TYPE_REMOTE = 2;
  private static final int VOLUME_CONTROL_FIXED = 0;
  private static final int VOLUME_CONTROL_ABSOLUTE = 2;
  private static final int OPTIMISTIC_VOLUME_TIMEOUT = 1000;
  /** MediaSession.FLAG_EXCLUSIVE_GLOBAL_PRIORITY. */
  private static final int FLAG_EXCLUSIVE_GLOBAL_PRIORITY = 1 << 16;
  /** PlaybackState.STATE_*. */
  private static final int STATE_NONE = 0;
  private static final int STATE_PLAYING = 3;
  private static final int STATE_FAST_FORWARDING = 4;
  private static final int STATE_REWINDING = 5;
  private static final int STATE_BUFFERING = 6;
  private static final int STATE_CONNECTING = 8;
  private static final int STATE_SKIPPING_TO_PREVIOUS = 9;
  private static final int STATE_SKIPPING_TO_NEXT = 10;
  private static final int SYSTEM_UID = 1000;

  final int ownerPid;
  final int ownerUid;
  final String packageName;
  private final String overridePackageName;
  private final String tag;
  private final Bundle sessionInfo;
  private final MediaSessionService service;
  private final Handler handler;
  private final ISessionCallback callback;
  private final Controller controller = new Controller();
  private final IBinder.DeathRecipient ownerDeath;
  final Session session = new Session();
  final MediaSession.Token token;

  private final Object lock = new Object();
  private final CopyOnWriteArrayList<Listener> listeners = new CopyOnWriteArrayList<>();
  private long flags;
  private Receiver mediaButtonReceiver;
  private PendingIntent launchIntent;
  private Bundle extras;
  private MediaMetadata metadata;
  private PlaybackState playbackState;
  private List<MediaSession.QueueItem> queue;
  private CharSequence queueTitle;
  private int ratingType;
  private AudioAttributes audioAttributes;
  private int volumeType = PLAYBACK_TYPE_LOCAL;
  private int volumeControlType = VOLUME_CONTROL_ABSOLUTE;
  private int maxVolume;
  private int currentVolume;
  private int optimisticVolume = -1;
  private String volumeControlId;
  private boolean active;
  private boolean destroyed;
  private long duration = -1;

  /** ISessionControllerCallbackHolder. */
  private static final class Listener {
    final ISessionControllerCallback callback;
    final IBinder.DeathRecipient death;

    Listener(ISessionControllerCallback callback, IBinder.DeathRecipient death) {
      this.callback = callback;
      this.death = death;
    }
  }

  /** MediaButtonReceiverHolder: who gets the media keys once the session has gone. */
  static final class Receiver {
    final PendingIntentController.Record pendingIntent;
    final ComponentName component;
    final String packageName;

    Receiver(PendingIntentController.Record pendingIntent, ComponentName component, String packageName) {
      this.pendingIntent = pendingIntent;
      this.component = component;
      this.packageName = packageName;
    }
  }

  MediaSessionRecord(int ownerPid, int ownerUid, String packageName, String overridePackageName, ISessionCallback callback,
      String tag, Bundle sessionInfo, MediaSessionService service, Handler handler) {
    this.ownerPid = ownerPid;
    this.ownerUid = ownerUid;
    this.packageName = packageName;
    this.overridePackageName = overridePackageName;
    this.callback = callback;
    this.tag = tag;
    this.sessionInfo = sessionInfo;
    this.service = service;
    this.handler = handler;
    this.audioAttributes = MediaSessionService.defaultAttributes();
    this.token = new MediaSession.Token(ownerUid, controller);
    this.ownerDeath = () -> service.onSessionDied(this);
    try {
      callback.asBinder().linkToDeath(ownerDeath, 0);
    } catch (Exception e) {
      throw new RuntimeException("Media Session owner died prematurely.", e);
    }
  }

  @Override
  public String toString() {
    return packageName + "/" + tag;
  }

  String ownerPackageName() {
    return overridePackageName == null || overridePackageName.isEmpty() ? packageName : overridePackageName;
  }

  boolean isActive() {
    return active && !destroyed;
  }

  boolean checkPlaybackActiveState(boolean expected) {
    PlaybackState state = playbackState;
    return state != null && state.isActive() == expected;
  }

  boolean isPlaybackTypeLocal() {
    return volumeType == PLAYBACK_TYPE_LOCAL;
  }

  boolean canHandleVolumeKey() {
    return isPlaybackTypeLocal() || volumeControlType != VOLUME_CONTROL_FIXED;
  }

  /**
   * adjustVolume: of a local session the stream of its sound (with useSuggested, from a key, the one that is heard if it
   * plays nothing), of a remote one what its application makes of it.
   */
  void adjustVolume(String caller, String opPackageName, int pid, int uid, boolean asSystemService, int direction, int flags,
      boolean useSuggested) {
    int flagPlaySound = flags & StreamVolumes.FLAG_PLAY_SOUND;
    int kept = checkPlaybackActiveState(true) ? flags & ~flagPlaySound : flags;
    if (isPlaybackTypeLocal()) {
      int stream = volumeStream();
      String by = asSystemService ? "android" : opPackageName;
      int byUid = asSystemService ? SYSTEM_UID : uid;
      StreamVolumes volumes = service.audio.volumes;
      handler.post(() -> MediaSessionService.changeVolume(() -> {
        if (!useSuggested) {
          volumes.adjust(stream, direction, kept, by, byUid);
        } else if (StreamVolumes.isStreamActive(stream)) {
          volumes.adjustSuggested(direction, stream, kept, by, byUid);
        } else {
          volumes.adjustSuggested(direction, StreamVolumes.USE_DEFAULT_STREAM_TYPE, kept | flagPlaySound, by, byUid);
        }
      }));
      return;
    }
    // Muting (AudioManager.ADJUST_MUTE, UNMUTE, TOGGLE_MUTE) is not for remote playback.
    if (volumeControlType == VOLUME_CONTROL_FIXED || Math.abs(direction) > 1 || isClosed()) return;
    tell("onAdjustVolume", () -> callback.onAdjustVolume(asSystemService ? "android" : caller,
        asSystemService ? android.os.Process.myPid() : pid, asSystemService ? SYSTEM_UID : uid, direction));
    showVolume((optimisticVolume < 0 ? currentVolume : optimisticVolume) + direction);
  }

  Receiver mediaButtonReceiver() {
    return mediaButtonReceiver;
  }

  boolean isClosed() {
    synchronized (lock) {
      return destroyed;
    }
  }

  void close() {
    synchronized (lock) {
      if (destroyed) return;
      destroyed = true;
      // What a controller reads of a session that has gone (ControllerStub without its record).
      playbackState = null;
      metadata = null;
      queue = null;
      queueTitle = null;
      extras = null;
      launchIntent = null;
      flags = 0;
      ratingType = 0;
    }
    callback.asBinder().unlinkToDeath(ownerDeath, 0);
    handler.post(() -> {
      for (Listener l : listeners) {
        tell("onSessionDestroyed", () -> {
          l.callback.asBinder().unlinkToDeath(l.death, 0);
          l.callback.onSessionDestroyed();
        });
      }
      listeners.clear();
    });
  }

  private interface Call {
    void run() throws Exception;
  }

  /** A call to another process; false when it has died. */
  private boolean tell(String what, Call call) {
    try {
      call.run();
      return true;
    } catch (Exception e) {
      System.err.println("W/MediaSessionRecord: " + this + ": " + what + ": " + e);
      return false;
    }
  }

  private interface ListenerCall {
    void tell(ISessionControllerCallback callback) throws Exception;
  }

  /** performOnCallbackHolders, on the handler; a dead controller is forgotten. */
  private void push(String what, ListenerCall call) {
    handler.post(() -> {
      if (isClosed()) return;
      for (Listener l : listeners) {
        if (!tell(what, () -> call.tell(l.callback))) listeners.remove(l);
      }
    });
  }

  private void pushVolume() {
    push("onVolumeInfoChanged", c -> c.onVolumeInfoChanged(volumeAttributes()));
  }

  private int volumeStream() {
    // AudioManager.USE_DEFAULT_STREAM_TYPE: the stream of the default attributes.
    int stream = audioAttributes.getVolumeControlStream();
    return stream == Integer.MIN_VALUE ? MediaSessionService.defaultAttributes().getVolumeControlStream() : stream;
  }

  private MediaController.PlaybackInfo volumeAttributes() {
    synchronized (lock) {
      if (volumeType == PLAYBACK_TYPE_REMOTE) {
        return new MediaController.PlaybackInfo(volumeType, volumeControlType, maxVolume,
            optimisticVolume != -1 ? optimisticVolume : currentVolume, audioAttributes, volumeControlId);
      }
    }
    int stream = volumeStream();
    return new MediaController.PlaybackInfo(PLAYBACK_TYPE_LOCAL, VOLUME_CONTROL_ABSOLUTE, service.audio.getStreamMaxVolume(stream),
        service.audio.getStreamVolume(stream), audioAttributes, null);
  }

  private final Runnable clearOptimisticVolume = () -> {
    boolean update = optimisticVolume != currentVolume;
    optimisticVolume = -1;
    if (update) pushVolume();
  };

  /** The volume a controller asked of a remote session, shown until the session tells its own. */
  private void showVolume(int volume) {
    int before = optimisticVolume < 0 ? currentVolume : optimisticVolume;
    optimisticVolume = Math.max(0, Math.min(volume, maxVolume));
    handler.removeCallbacks(clearOptimisticVolume);
    handler.postDelayed(clearOptimisticVolume, OPTIMISTIC_VOLUME_TIMEOUT);
    if (before != optimisticVolume) pushVolume();
  }

  /** getStateWithUpdatedPosition: the position of a session that plays moves with the clock. */
  private PlaybackState stateNow() {
    PlaybackState state;
    long end;
    synchronized (lock) {
      if (destroyed) return null;
      state = playbackState;
      end = duration;
    }
    if (state == null) return null;
    int s = state.getState();
    long updated = state.getLastPositionUpdateTime();
    if ((s != STATE_PLAYING && s != STATE_FAST_FORWARDING && s != STATE_REWINDING) || updated <= 0) return state;
    long now = SystemClock.elapsedRealtime();
    long position = (long) (state.getPlaybackSpeed() * (now - updated)) + state.getPosition();
    if (end >= 0 && position > end) {
      position = end;
    } else if (position < 0) {
      position = 0;
    }
    return new PlaybackState.Builder(state).setState(s, position, state.getPlaybackSpeed(), now).build();
  }

  /** SessionCb.sendMediaButton, from the service: a media key. */
  boolean sendMediaButton(String caller, int pid, int uid, boolean asSystemService, KeyEvent event) {
    return tell("onMediaButton", () -> {
      if (asSystemService) {
        callback.onMediaButton("android", android.os.Process.myPid(), SYSTEM_UID, mediaButtonIntent(event), 0, null);
      } else {
        callback.onMediaButton(caller, pid, uid, mediaButtonIntent(event), 0, null);
      }
    });
  }

  static Intent mediaButtonIntent(KeyEvent event) {
    Intent intent = new Intent("android.intent.action.MEDIA_BUTTON");
    aa.host.Reflect.call(intent, "putExtra", "android.intent.extra.KEY_EVENT", event);
    return intent;
  }

  private static boolean transition(int state) {
    return state == STATE_BUFFERING || state == STATE_CONNECTING || state == STATE_PLAYING;
  }

  /** SessionStub: the side of the application. */
  final class Session extends ISession.Stub {
    public void destroySession() {
      service.onSessionDied(MediaSessionRecord.this);
    }

    public void sendEvent(String event, Bundle data) {
      Bundle copy = data == null ? null : new Bundle(data);
      push("onEvent", c -> c.onEvent(event, copy));
    }

    public ISessionController getController() {
      return controller;
    }

    public void setActive(boolean value) {
      active = value;
      service.onSessionActiveStateChanged(MediaSessionRecord.this);
    }

    /** The session of a call, above every other, is telecom's alone; its priority is not done. */
    public void setFlags(int value) {
      if ((value & FLAG_EXCLUSIVE_GLOBAL_PRIORITY) != 0) service.enforcePhoneStatePermission();
      flags = value;
    }

    public void setMediaButtonReceiver(PendingIntent pi) {
      PendingIntentController.Record record = null;
      if (pi != null && pi.getTarget() instanceof PendingIntentController.Record) {
        record = (PendingIntentController.Record) pi.getTarget();
      }
      if (record != null && record.isActivity()) {
        // THROW_FOR_ACTIVITY_MEDIA_BUTTON_RECEIVER, enabled since VANILLA_ICE_CREAM.
        if (service.targetSdk(packageName) >= 35) {
          throw new IllegalArgumentException("The media button receiver cannot be set to an activity.");
        }
        System.err.println("W/MediaSessionRecord: Ignoring invalid media button receiver targeting an activity.");
        return;
      }
      mediaButtonReceiver = record == null ? null : new Receiver(record, null, packageName);
      service.onMediaButtonReceiverChanged(MediaSessionRecord.this);
    }

    public void setMediaButtonBroadcastReceiver(ComponentName receiver) {
      if (receiver != null) {
        if (!packageName.equals(receiver.getPackageName())) {
          throw new IllegalArgumentException("receiver does not belong to package name provided to MediaSessionRecord. Pkg = "
              + packageName + ", Receiver Pkg = " + receiver.getPackageName());
        }
        if (!service.receiverExists(receiver)) {
          // THROW_FOR_INVALID_BROADCAST_RECEIVER, enabled since UPSIDE_DOWN_CAKE.
          if (service.targetSdk(packageName) >= 34) throw new IllegalArgumentException("Invalid component name: " + receiver);
          System.err.println("W/MediaSessionRecord: setMediaButtonBroadcastReceiver(): Ignoring invalid component name=" + receiver);
          return;
        }
      }
      mediaButtonReceiver = receiver == null ? null : new Receiver(null, receiver, packageName);
      service.onMediaButtonReceiverChanged(MediaSessionRecord.this);
    }

    public void setLaunchPendingIntent(PendingIntent pi) {
      launchIntent = pi;
    }

    public void setMetadata(MediaMetadata value, long newDuration, String description) {
      synchronized (lock) {
        duration = newDuration;
        metadata = value;
      }
      push("onMetadataChanged", c -> c.onMetadataChanged(metadata));
    }

    public void setPlaybackState(PlaybackState state) {
      int before = playbackState == null ? STATE_NONE : playbackState.getState();
      int now = state == null ? STATE_NONE : state.getState();
      boolean first = now == STATE_FAST_FORWARDING || now == STATE_REWINDING || now == STATE_SKIPPING_TO_PREVIOUS
          || now == STATE_SKIPPING_TO_NEXT || (!transition(before) && transition(now));
      synchronized (lock) {
        playbackState = state;
      }
      service.onSessionPlaybackStateChanged(MediaSessionRecord.this, first);
      push("onPlaybackStateChanged", c -> c.onPlaybackStateChanged(playbackState));
    }

    public void resetQueue() {
      setQueue(null);
    }

    public IBinder getBinderForSetQueue() {
      return new ParcelableListBinder<>(MediaSession.QueueItem.class, this::setQueue);
    }

    private void setQueue(List<MediaSession.QueueItem> items) {
      synchronized (lock) {
        queue = items;
      }
      push("onQueueChanged", c -> {
        ParceledListSlice<MediaSession.QueueItem> slice = null;
        List<MediaSession.QueueItem> current = queue;
        if (current != null) {
          slice = new ParceledListSlice<>(new ArrayList<>(current));
          // One item in the message, the others asked for: the message may be as large as they like.
          slice.setInlineCountLimit(1);
        }
        c.onQueueChanged(slice);
      });
    }

    public void setQueueTitle(CharSequence title) {
      queueTitle = title;
      push("onQueueTitleChanged", c -> c.onQueueTitleChanged(queueTitle));
    }

    public void setExtras(Bundle value) {
      synchronized (lock) {
        extras = value == null ? null : new Bundle(value);
      }
      push("onExtrasChanged", c -> c.onExtrasChanged(extras));
    }

    public void setRatingType(int type) {
      ratingType = type;
    }

    public void setCurrentVolume(int volume) {
      currentVolume = volume;
      pushVolume();
    }

    public void setPlaybackToLocal(AudioAttributes attributes) {
      boolean changed;
      synchronized (lock) {
        changed = volumeType == PLAYBACK_TYPE_REMOTE;
        volumeType = PLAYBACK_TYPE_LOCAL;
        volumeControlId = null;
        if (attributes != null) audioAttributes = attributes;
      }
      if (changed) pushVolume();
    }

    public void setPlaybackToRemote(int control, int max, String controlId) {
      boolean changed;
      synchronized (lock) {
        changed = volumeType == PLAYBACK_TYPE_LOCAL;
        volumeType = PLAYBACK_TYPE_REMOTE;
        volumeControlType = control;
        maxVolume = max;
        volumeControlId = controlId;
      }
      if (changed) pushVolume();
    }
  }

  private static int pid() {
    return Binder.getCallingPid();
  }

  private static int uid() {
    return Binder.getCallingUid();
  }

  /** ControllerStub: the side of the controllers, who hold the session's token. */
  private final class Controller extends ISessionController.Stub {
    /** An order for the application; a destroyed session takes none (the token outlives it). */
    private void order(String what, Call call) {
      if (isClosed()) {
        System.err.println("W/MediaSessionRecord: Ignoring call to destroyed session");
        return;
      }
      tell(what, call);
    }

    public void sendCommand(String caller, String command, Bundle args, ResultReceiver cb) {
      order("onCommand", () -> callback.onCommand(caller, pid(), uid(), command, args, cb));
    }

    public boolean sendMediaButton(String caller, KeyEvent event) {
      if (isClosed()) return false;
      return tell("onMediaButtonFromController",
          () -> callback.onMediaButtonFromController(caller, pid(), uid(), mediaButtonIntent(event)));
    }

    public void registerCallback(String caller, ISessionControllerCallback cb) {
      IBinder binder = cb.asBinder();
      if (isClosed()) {
        tell("onSessionDestroyed", cb::onSessionDestroyed);
        return;
      }
      synchronized (lock) {
        for (Listener l : listeners) if (binder.equals(l.callback.asBinder())) return;
        Listener l = new Listener(cb, () -> unregisterCallback(cb));
        listeners.add(l);
        if (!tell("registerCallback", () -> binder.linkToDeath(l.death, 0))) listeners.remove(l);
      }
    }

    public void unregisterCallback(ISessionControllerCallback cb) {
      IBinder binder = cb.asBinder();
      synchronized (lock) {
        for (Listener l : listeners) {
          if (!binder.equals(l.callback.asBinder())) continue;
          tell("unregisterCallback", () -> binder.unlinkToDeath(l.death, 0));
          listeners.remove(l);
        }
      }
    }

    public String getPackageName() {
      return ownerPackageName();
    }

    public String getTag() {
      return isClosed() ? "" : tag;
    }

    public Bundle getSessionInfo() {
      return isClosed() ? new Bundle() : sessionInfo;
    }

    public PendingIntent getLaunchPendingIntent() {
      return launchIntent;
    }

    public long getFlags() {
      return flags;
    }

    public MediaController.PlaybackInfo getVolumeAttributes() {
      return volumeAttributes();
    }

    public void adjustVolume(String caller, String opPackageName, int direction, int volumeFlags) {
      if (isClosed()) return;
      MediaSessionRecord.this.adjustVolume(caller, opPackageName, pid(), uid(), false, direction, volumeFlags, false);
    }

    public void setVolumeTo(String caller, String opPackageName, int value, int volumeFlags) {
      if (isClosed()) return;
      if (isPlaybackTypeLocal()) {
        int stream = volumeStream();
        int uid = uid();
        handler.post(() -> MediaSessionService.changeVolume(
            () -> service.audio.volumes.set(stream, value, volumeFlags, opPackageName, uid)));
        return;
      }
      if (volumeControlType != VOLUME_CONTROL_ABSOLUTE) return;
      int volume = Math.max(0, Math.min(value, maxVolume));
      order("onSetVolumeTo", () -> callback.onSetVolumeTo(caller, pid(), uid(), volume));
      showVolume(volume);
    }

    public void prepare(String caller) {
      order("onPrepare", () -> callback.onPrepare(caller, pid(), uid()));
    }

    public void prepareFromMediaId(String caller, String mediaId, Bundle args) {
      order("onPrepareFromMediaId", () -> callback.onPrepareFromMediaId(caller, pid(), uid(), mediaId, args));
    }

    public void prepareFromSearch(String caller, String query, Bundle args) {
      order("onPrepareFromSearch", () -> callback.onPrepareFromSearch(caller, pid(), uid(), query, args));
    }

    public void prepareFromUri(String caller, Uri uri, Bundle args) {
      order("onPrepareFromUri", () -> callback.onPrepareFromUri(caller, pid(), uid(), uri, args));
    }

    public void play(String caller) {
      order("onPlay", () -> callback.onPlay(caller, pid(), uid()));
    }

    public void playFromMediaId(String caller, String mediaId, Bundle args) {
      order("onPlayFromMediaId", () -> callback.onPlayFromMediaId(caller, pid(), uid(), mediaId, args));
    }

    public void playFromSearch(String caller, String query, Bundle args) {
      order("onPlayFromSearch", () -> callback.onPlayFromSearch(caller, pid(), uid(), query, args));
    }

    public void playFromUri(String caller, Uri uri, Bundle args) {
      order("onPlayFromUri", () -> callback.onPlayFromUri(caller, pid(), uid(), uri, args));
    }

    public void skipToQueueItem(String caller, long id) {
      order("onSkipToTrack", () -> callback.onSkipToTrack(caller, pid(), uid(), id));
    }

    public void pause(String caller) {
      order("onPause", () -> callback.onPause(caller, pid(), uid()));
    }

    public void stop(String caller) {
      order("onStop", () -> callback.onStop(caller, pid(), uid()));
    }

    public void next(String caller) {
      order("onNext", () -> callback.onNext(caller, pid(), uid()));
    }

    public void previous(String caller) {
      order("onPrevious", () -> callback.onPrevious(caller, pid(), uid()));
    }

    public void fastForward(String caller) {
      order("onFastForward", () -> callback.onFastForward(caller, pid(), uid()));
    }

    public void rewind(String caller) {
      order("onRewind", () -> callback.onRewind(caller, pid(), uid()));
    }

    public void seekTo(String caller, long position) {
      order("onSeekTo", () -> callback.onSeekTo(caller, pid(), uid(), position));
    }

    public void rate(String caller, Rating rating) {
      order("onRate", () -> callback.onRate(caller, pid(), uid(), rating));
    }

    public void setPlaybackSpeed(String caller, float speed) {
      order("onSetPlaybackSpeed", () -> callback.onSetPlaybackSpeed(caller, pid(), uid(), speed));
    }

    public void sendCustomAction(String caller, String action, Bundle args) {
      order("onCustomAction", () -> callback.onCustomAction(caller, pid(), uid(), action, args));
    }

    public MediaMetadata getMetadata() {
      return metadata;
    }

    public PlaybackState getPlaybackState() {
      return stateNow();
    }

    public ParceledListSlice getQueue() {
      List<MediaSession.QueueItem> items = queue;
      return items == null ? null : new ParceledListSlice<>(items);
    }

    public CharSequence getQueueTitle() {
      return queueTitle;
    }

    public Bundle getExtras() {
      return extras;
    }

    public int getRatingType() {
      return ratingType;
    }
  }
}
