package aa.host.services;

import android.content.ComponentName;
import android.content.Intent;
import android.content.pm.ApplicationInfo;
import android.media.AudioAttributes;
import android.media.AudioPlaybackConfiguration;
import android.media.session.IActiveSessionsListener;
import android.media.session.IOnMediaKeyEventDispatchedListener;
import android.media.session.IOnMediaKeyEventSessionChangedListener;
import android.media.session.ISession;
import android.media.session.ISessionCallback;
import android.media.session.ISessionManager;
import android.media.session.MediaSession;
import android.os.Binder;
import android.os.Bundle;
import android.os.Handler;
import android.os.HandlerThread;
import android.os.IBinder;
import android.view.KeyEvent;
import java.util.ArrayList;
import java.util.Arrays;
import java.util.HashMap;
import java.util.HashSet;
import java.util.List;
import java.util.Map;
import java.util.Set;

/**
 * The "media_session" service (MediaSessionService and MediaSessionStack of Android 17): the sessions of the applications
 * ({@link MediaSessionRecord}), in their order of priority, those who are told of the active ones, and the media keys,
 * which go to the session of the application that played last, or once it has gone to the receiver it had named.
 *
 * Not done: the volume keys (AudioService changes no volume), the voice search of a long press (no application answers it),
 * notification listeners allowed to control media (none can be enabled), the session of a call, sessions of media2, the
 * receiver remembered from one start to the next.
 */
public final class MediaSessionService extends ISessionManager.Stub {
  private static final int SESSION_CREATION_LIMIT_PER_UID = 100;
  /** AudioPlaybackConfiguration.PLAYER_TYPE_JAM_SOUNDPOOL. */
  private static final int PLAYER_TYPE_JAM_SOUNDPOOL = 3;
  private static final int KEYCODE_HEADSETHOOK = 79;
  private static final int KEYCODE_MEDIA_PLAY_PAUSE = 85;
  private static final int ACTION_DOWN = 0;
  private static final int ACTION_UP = 1;
  /** KeyEvent.FLAG_LONG_PRESS, Intent.FLAG_RECEIVER_FOREGROUND. */
  private static final int FLAG_LONG_PRESS = 0x80;
  private static final int FLAG_RECEIVER_FOREGROUND = 0x10000000;

  private final PackageService packages;
  final AudioService audio;
  private final Object lock = new Object();
  private Handler handler;

  /** MediaSessionStack: the last that began to play first. */
  private final List<MediaSessionRecord> sessions = new ArrayList<>();
  private MediaSessionRecord mediaButtonSession;
  private MediaSessionRecord.Receiver lastReceiver;

  /** Those told of the active sessions, by binder: SessionsListenerRecord, or one package's (filter). */
  private final Map<IBinder, ActiveListener> activeListeners = new HashMap<>();
  private final Map<IBinder, IOnMediaKeyEventSessionChangedListener> keySessionListeners = new HashMap<>();
  private final Map<IBinder, IOnMediaKeyEventDispatchedListener> keyListeners = new HashMap<>();

  private static final class ActiveListener {
    final IActiveSessionsListener listener;
    final String packageName;

    ActiveListener(IActiveSessionsListener listener, String packageName) {
      this.listener = listener;
      this.packageName = packageName;
    }
  }

  public MediaSessionService(PackageService packages, AudioService audio) {
    this.packages = packages;
    this.audio = audio;
    audio.setPlayerMonitor(this::playersChanged);
  }

  /** The thread of the records (mRecordThread), with the first session. */
  private Handler handler() {
    synchronized (lock) {
      if (handler == null) {
        HandlerThread thread = new HandlerThread("MediaSessionRecordThread");
        thread.start();
        handler = new Handler(thread.getLooper());
      }
      return handler;
    }
  }

  static AudioAttributes defaultAttributes() {
    return new AudioAttributes.Builder().setUsage(1).build();  // USAGE_MEDIA
  }

  // --- who may what ---

  private boolean isSameApp(String packageName, int uid) {
    String[] own = packageName == null || packageName.isEmpty() ? null : packages.getPackagesForUid(uid);
    if (own != null) for (String p : own) if (p.equals(packageName)) return true;
    return false;
  }

  /** MediaServerUtils.enforcePackageName. */
  private void enforcePackageName(String packageName, int uid) {
    if (uid == 0 || uid == 2000) return;
    if (packageName == null || packageName.isEmpty()) throw new IllegalArgumentException("packageName may not be empty");
    if (!isSameApp(packageName, uid)) {
      throw new IllegalArgumentException("packageName does not belong to the calling uid; pkg=" + packageName + ", uid=" + uid + " ("
          + Arrays.toString(packages.getPackagesForUid(uid)) + ")");
    }
  }

  private boolean hasMediaControlPermission(int uid) {
    return uid == 0 || uid == 1000 || packages.checkUidPermission("android.permission.MEDIA_CONTENT_CONTROL", uid) == 0;
  }

  private void enforceMediaPermissions(int uid) {
    if (hasMediaControlPermission(uid) || packages.checkUidPermission("android.permission.STATUS_BAR_SERVICE", uid) == 0) return;
    throw new SecurityException("Missing permission to control media.");
  }

  void enforcePhoneStatePermission() {
    if (packages.checkUidPermission("android.permission.MODIFY_PHONE_STATE", Binder.getCallingUid()) != 0) {
      throw new SecurityException("Must hold the MODIFY_PHONE_STATE permission.");
    }
  }

  private void handleIncomingUser(int uid, int userId, String packageName) {
    // One user; UserHandle.USER_ALL and USER_CURRENT are for those who may act on every one of them.
    if (userId == 0 || packages.checkUidPermission("android.permission.INTERACT_ACROSS_USERS_FULL", uid) == 0) return;
    throw new SecurityException("Permission denied while calling from " + packageName + " with user id: " + userId
        + "; Need to run as either the calling user id (0), or with android.permission.INTERACT_ACROSS_USERS_FULL permission");
  }

  /** The caller asks for its own sessions, or may see everyone's (verifySessionsRequest). */
  private void verifySessionsRequest(ComponentName component, int userId, String packageNameFilter) {
    int uid = Binder.getCallingUid();
    if (isSameApp(packageNameFilter, uid)) {
      handleIncomingUser(uid, userId, packageNameFilter);
      return;
    }
    String packageName = component == null ? null : component.getPackageName();
    if (component != null) enforcePackageName(packageName, uid);
    handleIncomingUser(uid, userId, packageName);
    enforceMediaPermissions(uid);
  }

  int targetSdk(String packageName) {
    ApplicationInfo info = packages.getApplicationInfo(packageName, 0, 0);
    return info == null ? Integer.MAX_VALUE : info.targetSdkVersion;
  }

  boolean receiverExists(ComponentName receiver) {
    Intent intent = new Intent("android.intent.action.MEDIA_BUTTON");
    intent.setComponent(receiver);
    return !packages.queryIntentReceivers(intent, null, 0, 0).getList().isEmpty();
  }

  // --- sessions ---

  public ISession createSession(String packageName, String overridePackageName, ISessionCallback cb, String tag,
      Bundle sessionInfo, int userId) {
    int pid = Binder.getCallingPid();
    int uid = Binder.getCallingUid();
    enforcePackageName(packageName, uid);
    handleIncomingUser(uid, userId, packageName);
    if (cb == null) throw new IllegalArgumentException("Controller callback cannot be null");
    if (overridePackageName != null && !packageName.equals(overridePackageName) && uid != 1000
        && packages.checkUidPermission("android.permission.OVERRIDE_MEDIA_SESSION_OWNER", uid) != 0) {
      throw new SecurityException("OVERRIDE_MEDIA_SESSION_OWNER is required for registering media session for other applications");
    }
    Handler h = handler();
    synchronized (lock) {
      int count = 0;
      for (MediaSessionRecord s : sessions) if (s.ownerUid == uid) count++;
      if (count >= SESSION_CREATION_LIMIT_PER_UID && !hasMediaControlPermission(uid)) {
        throw new RuntimeException("Created too many sessions. count=" + count + ")");
      }
      MediaSessionRecord record =
          new MediaSessionRecord(pid, uid, packageName, overridePackageName, cb, tag, sessionInfo, this, h);
      sessions.add(record);
      updateMediaButtonSessionIfNeeded();
      postSessionsChanged();
      return record.session;
    }
  }

  void onSessionDied(MediaSessionRecord record) {
    synchronized (lock) {
      if (record.isClosed()) return;
      sessions.remove(record);
      if (mediaButtonSession == record) updateMediaButtonSession(null);
      record.close();
      postSessionsChanged();
    }
  }

  void onSessionActiveStateChanged(MediaSessionRecord record) {
    synchronized (lock) {
      if (sessions.contains(record)) postSessionsChanged();
    }
  }

  /** MediaSessionStack.onPlaybackStateChanged. */
  void onSessionPlaybackStateChanged(MediaSessionRecord record, boolean first) {
    synchronized (lock) {
      if (!sessions.contains(record)) return;
      if (first) {
        sessions.remove(record);
        sessions.add(0, record);
      }
      if (mediaButtonSession != null && mediaButtonSession.ownerUid == record.ownerUid) {
        MediaSessionRecord best = findMediaButtonSession(record.ownerUid);
        if (best != mediaButtonSession) updateMediaButtonSession(best);
      }
    }
  }

  void onMediaButtonReceiverChanged(MediaSessionRecord record) {
    synchronized (lock) {
      if (record == mediaButtonSession) lastReceiver = record.mediaButtonReceiver();
    }
  }

  /** MediaSessionStack.getPriorityList of the active sessions: those that play first. */
  private List<MediaSessionRecord> activeSessions() {
    List<MediaSessionRecord> out = new ArrayList<>();
    int playing = 0;
    for (MediaSessionRecord s : sessions) {
      if (!s.isActive()) continue;
      if (s.checkPlaybackActiveState(true)) {
        out.add(playing++, s);
      } else {
        out.add(s);
      }
    }
    return out;
  }

  private List<MediaSession.Token> tokens(String packageNameFilter) {
    synchronized (lock) {
      List<MediaSession.Token> out = new ArrayList<>();
      for (MediaSessionRecord s : activeSessions()) {
        if (packageNameFilter == null || packageNameFilter.equals(s.ownerPackageName())) out.add(s.token);
      }
      return out;
    }
  }

  public List getSessions(ComponentName componentName, int userId, String packageNameFilter) {
    verifySessionsRequest(componentName, userId, packageNameFilter);
    return tokens(packageNameFilter);
  }

  private interface Call {
    void run() throws Exception;
  }

  private static void tell(Call call) {
    try {
      call.run();
    } catch (Exception e) {
      System.err.println("W/MediaSessionService: " + e);
    }
  }

  private void whenDead(IBinder binder, Map<IBinder, ?> listeners) {
    tell(() -> binder.linkToDeath(() -> {
      synchronized (lock) {
        listeners.remove(binder);
      }
    }, 0));
  }

  public void addSessionsListener(IActiveSessionsListener listener, ComponentName componentName, int userId,
      String packageNameFilter) {
    if (listener == null) return;
    verifySessionsRequest(componentName, userId, packageNameFilter);
    IBinder binder = listener.asBinder();
    synchronized (lock) {
      if (activeListeners.putIfAbsent(binder, new ActiveListener(listener, packageNameFilter)) != null) return;
    }
    whenDead(binder, activeListeners);
  }

  public void removeSessionsListener(IActiveSessionsListener listener) {
    if (listener == null) return;
    synchronized (lock) {
      activeListeners.remove(listener.asBinder());
    }
  }

  public void removeSessionsListenerForPackage(IActiveSessionsListener listener) {
    removeSessionsListener(listener);
  }

  /** MessageHandler.postSessionsChanged: once for the changes in a row (pushSession1Changed, pushSessionForPackageChanged). */
  private final Runnable pushSessions = () -> {
    List<ActiveListener> to;
    synchronized (lock) {
      to = new ArrayList<>(activeListeners.values());
    }
    for (ActiveListener l : to) tell(() -> l.listener.onActiveSessionsChanged(tokens(l.packageName)));
  };

  private void postSessionsChanged() {
    Handler h = handler();
    h.removeCallbacks(pushSessions);
    h.post(pushSessions);
  }

  /** An application that controls media: the system's, or one with the permission. */
  public boolean isTrusted(String controllerPackageName, int controllerPid, int controllerUid) {
    return hasMediaControlPermission(controllerUid);
  }

  public boolean isGlobalPriorityActive() {
    return false;
  }

  // --- the application that plays (AudioPlayerStateMonitor) ---

  private final Set<Integer> playingUids = new HashSet<>();
  private Map<Integer, AudioPlaybackConfiguration> playingBefore = new HashMap<>();
  /** The last that began to play first. */
  private final List<Integer> sortedUids = new ArrayList<>();

  /** AudioManagerPlaybackListener.onPlaybackConfigChanged. */
  private void playersChanged(List<AudioPlaybackConfiguration> players) {
    synchronized (lock) {
      playingUids.clear();
      Map<Integer, AudioPlaybackConfiguration> playing = new HashMap<>();
      boolean started = false;
      for (AudioPlaybackConfiguration p : players) {
        if (!p.isActive()) continue;
        int uid = p.getClientUid();
        playingUids.add(uid);
        playing.put(p.getPlayerInterfaceId(), p);
        if (playingBefore.containsKey(p.getPlayerInterfaceId())) continue;
        started |= p.getPlayerType() != PLAYER_TYPE_JAM_SOUNDPOOL;
        sortedUids.remove((Integer) uid);
        sortedUids.add(0, uid);
      }
      if (!playingUids.isEmpty() && !playingUids.contains(sortedUids.get(0))) {
        for (Integer uid : sortedUids) {
          if (!playingUids.contains(uid)) continue;
          sortedUids.remove(uid);
          sortedUids.add(0, uid);
          break;
        }
      }
      playingBefore = playing;
      if (started) updateMediaButtonSessionIfNeeded();
    }
  }

  /** The session of the application that played last, among its own the one in the state of its players. */
  private MediaSessionRecord findMediaButtonSession(int uid) {
    MediaSessionRecord found = null;
    for (MediaSessionRecord s : sessions) {
      if (s.ownerUid != uid) continue;
      if (s.checkPlaybackActiveState(playingUids.contains(uid))) return s;
      if (found == null) found = s;
    }
    return found;
  }

  private void updateMediaButtonSessionIfNeeded() {
    for (int uid : sortedUids) {
      MediaSessionRecord s = findMediaButtonSession(uid);
      if (s == null) continue;
      // cleanUpAudioPlaybackUids: those behind it that no longer play.
      for (int i = sortedUids.size() - 1; i >= 0 && sortedUids.get(i) != uid; i--) {
        if (!playingUids.contains(sortedUids.get(i))) sortedUids.remove(i);
      }
      if (s != mediaButtonSession) updateMediaButtonSession(s);
      return;
    }
  }

  private void updateMediaButtonSession(MediaSessionRecord s) {
    mediaButtonSession = s;
    if (s != null) lastReceiver = s.mediaButtonReceiver();
    postSessionsChanged();
    for (IOnMediaKeyEventSessionChangedListener l : new ArrayList<>(keySessionListeners.values())) tellKeySession(l);
  }

  // --- media keys ---

  private void tellKeySession(IOnMediaKeyEventSessionChangedListener listener) {
    MediaSessionRecord s = mediaButtonSession;
    String packageName = s != null ? s.packageName : lastReceiver != null ? lastReceiver.packageName : "";
    handler().post(() -> tell(() -> listener.onMediaKeyEventSessionChanged(packageName, s == null ? null : s.token)));
  }

  public MediaSession.Token getMediaKeyEventSession(String packageName) {
    int uid = Binder.getCallingUid();
    enforcePackageName(packageName, uid);
    enforceMediaPermissions(uid);
    synchronized (lock) {
      return mediaButtonSession == null ? null : mediaButtonSession.token;
    }
  }

  public String getMediaKeyEventSessionPackageName(String packageName) {
    int uid = Binder.getCallingUid();
    enforcePackageName(packageName, uid);
    enforceMediaPermissions(uid);
    synchronized (lock) {
      if (mediaButtonSession != null) return mediaButtonSession.packageName;
      return lastReceiver == null ? "" : lastReceiver.packageName;
    }
  }

  public void addOnMediaKeyEventSessionChangedListener(IOnMediaKeyEventSessionChangedListener listener, String packageName) {
    if (listener == null) return;
    int uid = Binder.getCallingUid();
    enforcePackageName(packageName, uid);
    enforceMediaPermissions(uid);
    synchronized (lock) {
      if (keySessionListeners.putIfAbsent(listener.asBinder(), listener) != null) return;
      tellKeySession(listener);
    }
    whenDead(listener.asBinder(), keySessionListeners);
  }

  public void removeOnMediaKeyEventSessionChangedListener(IOnMediaKeyEventSessionChangedListener listener) {
    if (listener == null) return;
    synchronized (lock) {
      keySessionListeners.remove(listener.asBinder());
    }
  }

  public void addOnMediaKeyEventDispatchedListener(IOnMediaKeyEventDispatchedListener listener) {
    if (listener == null) return;
    if (!hasMediaControlPermission(Binder.getCallingUid())) {
      throw new SecurityException("MEDIA_CONTENT_CONTROL permission is required to  add MediaKeyEventDispatchedListener");
    }
    synchronized (lock) {
      if (keyListeners.putIfAbsent(listener.asBinder(), listener) != null) return;
    }
    whenDead(listener.asBinder(), keyListeners);
  }

  public void removeOnMediaKeyEventDispatchedListener(IOnMediaKeyEventDispatchedListener listener) {
    if (listener == null) return;
    if (!hasMediaControlPermission(Binder.getCallingUid())) {
      throw new SecurityException("MEDIA_CONTENT_CONTROL permission is required to  remove MediaKeyEventDispatchedListener");
    }
    synchronized (lock) {
      keyListeners.remove(listener.asBinder());
    }
  }

  /** KeyEventHandler's tracking: a headset or play/pause key waits for its release, a long press is the voice search. */
  private KeyEvent trackedDown;
  private boolean longPressing;

  public void dispatchMediaKeyEvent(String packageName, boolean asSystemService, KeyEvent event, boolean needWakeLock) {
    if (event == null || !KeyEvent.isMediaSessionKey(event.getKeyCode()) || event.isCanceled()) return;
    int pid = Binder.getCallingPid();
    int uid = Binder.getCallingUid();
    int code = event.getKeyCode();
    boolean down = event.getAction() == ACTION_DOWN;
    boolean firstDown = down && event.getRepeatCount() == 0;
    synchronized (lock) {
      boolean same = trackedDown != null && trackedDown.getDownTime() == event.getDownTime() && trackedDown.getKeyCode() == code;
      if ((code != KEYCODE_HEADSETHOOK && code != KEYCODE_MEDIA_PLAY_PAUSE) || (!firstDown && !same)) {
        dispatchLocked(packageName, pid, uid, asSystemService, event);
        return;
      }
      if (firstDown) {
        trackedDown = event;
        longPressing = false;
        return;
      }
      if (down && (event.getFlags() & FLAG_LONG_PRESS) != 0 && event.getRepeatCount() == 1) longPressing = true;
      if (longPressing || event.getAction() != ACTION_UP) return;
      trackedDown = null;
      dispatchLocked(packageName, pid, uid, asSystemService, KeyEvent.changeAction(event, ACTION_DOWN));
      dispatchLocked(packageName, pid, uid, asSystemService, event);
    }
  }

  private void dispatchLocked(String packageName, int pid, int uid, boolean asSystemService, KeyEvent event) {
    MediaSessionRecord s = mediaButtonSession;
    if (s != null) {
      s.sendMediaButton(packageName, pid, uid, asSystemService, event);
      dispatched(event, s.packageName, s.token);
    } else if (lastReceiver != null) {
      // MediaButtonReceiverHolder.send.
      Intent intent = MediaSessionRecord.mediaButtonIntent(event);
      intent.addFlags(FLAG_RECEIVER_FOREGROUND);
      intent.putExtra("android.intent.extra.PACKAGE_NAME", asSystemService ? "android" : packageName);
      if (lastReceiver.pendingIntent != null) {
        ActivityTaskService.sIntentSenders.send(lastReceiver.pendingIntent, -1, intent, null);
      } else {
        intent.setComponent(lastReceiver.component);
        ActivityTaskService.sActivityService.sendSystemBroadcast(intent);
      }
      dispatched(event, lastReceiver.packageName, null);
    }
  }

  private void dispatched(KeyEvent event, String packageName, MediaSession.Token token) {
    for (IOnMediaKeyEventDispatchedListener l : new ArrayList<>(keyListeners.values())) {
      handler().post(() -> tell(() -> l.onMediaKeyEventDispatched(event, packageName, token)));
    }
  }

  /** To one session, whatever plays: for the system's own (Bluetooth, the screen's media player). */
  public boolean dispatchMediaKeyEventToSessionAsSystemService(String packageName, KeyEvent event, MediaSession.Token token) {
    int uid = Binder.getCallingUid();
    int pid = Binder.getCallingPid();
    synchronized (lock) {
      for (MediaSessionRecord s : sessions) {
        if (s.token.equals(token)) return s.sendMediaButton(packageName, pid, uid, true, event);
      }
    }
    return false;
  }
}
