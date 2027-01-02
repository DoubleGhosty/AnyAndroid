package aa.host.services;

import android.os.SystemClock;
import java.util.ArrayList;
import java.util.HashMap;
import java.util.HashSet;
import java.util.List;
import java.util.Map;
import java.util.Set;
import java.util.concurrent.CopyOnWriteArrayList;
import java.util.function.IntConsumer;

/**
 * What each uid may do while it is in front: the process capabilities of OomAdjuster and the delay AppOpsService gives them
 * (AppOpsUidStateTrackerImpl), android-17.0.0_r1. An application with an activity in front has them all; one that only has
 * foreground services has those of their types, if it was in front when it started them; the others have none. What is
 * gained counts at once, what is lost after five seconds: a recording goes on while the user passes to another application
 * and back.
 *
 * <p>A service also has those of a client bound with BIND_INCLUDE_CAPABILITIES (the speech recognizer, of the system).
 *
 * <p>Not done: a widget on the home screen, the instrumentation.
 * ActivityManager still tells every process in front (UidObservers).
 */
final class ForegroundUids {
  /** ActivityManager.PROCESS_CAPABILITY_FOREGROUND_LOCATION, _CAMERA, _MICROPHONE, _AUDIO_CONTROL. */
  static final int LOCATION = 1, CAMERA = 2, MICROPHONE = 4, AUDIO_CONTROL = 64;
  /** Not of ActivityManager: at least UID_STATE_FOREGROUND, for the operations without a capability of their own. */
  static final int FOREGROUND = 1 << 30;
  private static final int ALL = LOCATION | CAMERA | MICROPHONE | AUDIO_CONTROL | FOREGROUND;
  /** AppOpsService.Constants.TOP_STATE_SETTLE_TIME, FG_SERVICE_STATE_SETTLE_TIME. */
  private static final long SETTLE_MS = 5000;
  private static final int FIRST_APPLICATION_UID = 10000;

  private static final class State {
    int granted;
    long lossAt;  // when what is lost stops counting; 0: nothing is being lost
  }

  private static final Map<Integer, State> states = new HashMap<>();
  private static final List<IntConsumer> listeners = new CopyOnWriteArrayList<>();
  private static boolean pending;

  private ForegroundUids() {}

  /** Told the uid whose capabilities changed, on the background thread. */
  static void listen(IntConsumer listener) {
    listeners.add(listener);
  }

  private static final List<Runnable> importance = new CopyOnWriteArrayList<>();

  /** Told on the background thread when `important` may have changed, for any uid. */
  static void listenImportance(Runnable listener) {
    importance.add(listener);
  }

  /** At most IMPORTANCE_FOREGROUND_SERVICE: an activity in front or a foreground service, at once. */
  static boolean important(int uid) {
    return (now(uid, new HashSet<>()) & FOREGROUND) != 0;
  }

  /** Whether the uid has an activity in front, at once (PROCESS_STATE_TOP). */
  static boolean top(int uid) {
    return uid % 100000 < FIRST_APPLICATION_UID || ActivityTaskService.inFront(uid);
  }

  /** Without the delay. `seen`: the uids on the way here, as two services can be bound to each other. */
  private static int now(int uid, Set<Integer> seen) {
    if (top(uid)) return ALL;
    int out = ActiveServices.foregroundCapabilities(uid);
    if (!seen.add(uid)) return out;
    for (int client : ActiveServices.sharingClients(uid)) out |= now(client, seen);
    return out;
  }

  /** The capabilities of the uid, among those above. */
  static int of(int uid) {
    if (uid % 100000 < FIRST_APPLICATION_UID) return ALL;
    int now = now(uid, new HashSet<>());
    int before, after;
    synchronized (states) {
      State s = states.get(uid);
      if (s == null) {
        s = new State();
        s.granted = now;
        states.put(uid, s);
      }
      before = s.granted;
      long clock = SystemClock.elapsedRealtime();
      if ((s.granted & ~now) == 0) {
        s.granted = now;
        s.lossAt = 0;
      } else if (s.lossAt == 0) {
        s.granted |= now;
        s.lossAt = clock + SETTLE_MS;
        SystemBackground.handler().postDelayed(() -> of(uid), SETTLE_MS + 1);
      } else if (clock >= s.lossAt) {
        s.granted = now;
        s.lossAt = 0;
      } else {
        s.granted |= now;
      }
      after = s.granted;
    }
    if (after != before) SystemBackground.handler().post(() -> tell(uid));
    return after;
  }

  /** An activity or a foreground service has changed; may be called with their locks. */
  static void changed() {
    synchronized (states) {
      if (pending) return;
      pending = true;
    }
    SystemBackground.handler().post(() -> {
      List<Integer> known;
      synchronized (states) {
        pending = false;
        known = new ArrayList<>(states.keySet());
      }
      for (int uid : known) of(uid);
      for (Runnable r : importance) r.run();
    });
  }

  /** The last process of the uid has ended: nothing to wait for. */
  static void gone(int uid) {
    final boolean had;
    synchronized (states) {
      State s = states.remove(uid);
      had = s != null && s.granted != 0;
    }
    SystemBackground.handler().post(() -> {
      if (had) tell(uid);
      for (Runnable r : importance) r.run();
    });
  }

  private static void tell(int uid) {
    for (IntConsumer l : listeners) l.accept(uid);
  }
}
