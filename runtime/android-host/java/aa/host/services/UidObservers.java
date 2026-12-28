package aa.host.services;

import android.app.IUidObserver;
import android.os.Binder;
import android.os.IBinder;
import android.os.RemoteCallbackList;
import android.os.RemoteException;
import java.util.HashMap;
import java.util.HashSet;
import java.util.Map;
import java.util.Set;

/**
 * The observers of the uids' processes (UidObserverController of android-17.0.0_r1). A uid
 * becomes active with its first process and is gone with its last one. Its processes are always
 * told in front here (PROCESS_STATE_TOP, as getUidProcessState answers), so it is never idle nor
 * cached, and its process state changes only when it starts and ends.
 *
 * <p>The observers are told on the background thread, in the order of the changes
 * (UidObserverController's handler).
 */
final class UidObservers {
  /** ActivityManager.UID_OBSERVER_PROCSTATE, UID_OBSERVER_GONE, UID_OBSERVER_ACTIVE. */
  private static final int UID_OBSERVER_PROCSTATE = 1, UID_OBSERVER_GONE = 2, UID_OBSERVER_ACTIVE = 8;
  /** ActivityManager.UID_OBSERVER_CAPABILITY. */
  private static final int UID_OBSERVER_CAPABILITY = 32;
  /** ActivityManager.PROCESS_STATE_UNKNOWN, PROCESS_STATE_TOP, MIN_PROCESS_STATE, PROCESS_CAPABILITY_ALL. */
  private static final int PROCESS_STATE_UNKNOWN = -1, PROCESS_STATE_TOP = 2, MIN_PROCESS_STATE = 0;
  private static final int PROCESS_CAPABILITY_ALL = 511;

  /** UidObserverRegistration. */
  private static final class Registration {
    final int which, cutpoint;
    final IBinder token;
    /** The uids it watches; null for all of them. */
    final Set<Integer> uids;
    /** The last state told, by uid: with a cut point, only a crossing is told. */
    final Map<Integer, Integer> lastStates = new HashMap<>();

    Registration(int which, int cutpoint, IBinder token, int[] uids) {
      this.which = which;
      this.cutpoint = cutpoint;
      this.token = token;
      this.uids = uids == null ? null : new HashSet<>();
      if (uids != null) for (int uid : uids) this.uids.add(uid);
    }
  }

  private final RemoteCallbackList<IUidObserver> observers = new RemoteCallbackList<>();
  private final Set<Integer> active = new HashSet<>();

  /** register: the token names the registration for addUid and removeUid. */
  IBinder register(IUidObserver observer, int which, int cutpoint, String callingPackage, int[] uids) {
    IBinder token = new Binder("UidObserver-" + callingPackage + "-" + java.util.UUID.randomUUID());
    synchronized (observers) {
      observers.register(observer, new Registration(which, cutpoint, token, uids));
    }
    return token;
  }

  void unregister(IUidObserver observer) {
    synchronized (observers) {
      observers.unregister(observer);
    }
  }

  void addUid(IBinder token, int uid) {
    watch(token, uid, true);
  }

  void removeUid(IBinder token, int uid) {
    watch(token, uid, false);
  }

  private void watch(IBinder token, int uid, boolean add) {
    SystemBackground.handler().post(() -> {
      synchronized (observers) {
        boolean found = false;
        for (int i = observers.beginBroadcast() - 1; i >= 0; i--) {
          Registration r = (Registration) observers.getBroadcastCookie(i);
          if (!r.token.equals(token)) continue;
          found = true;
          if (r.uids != null && add) r.uids.add(uid);
          else if (r.uids != null) r.uids.remove(uid);
        }
        observers.finishBroadcast();
        if (!found) System.err.println("E/UidObserverController: Unable to find UidObserver by token");
      }
    });
  }

  /** A process of the uid is attached. */
  void started(int uid) {
    synchronized (active) {
      if (!active.add(uid)) return;
      SystemBackground.handler().post(() -> dispatch(uid, false));
    }
  }

  /** The last process of the uid is gone. */
  void gone(int uid) {
    synchronized (active) {
      if (!active.remove(uid)) return;
      SystemBackground.handler().post(() -> dispatch(uid, true));
    }
  }

  /** dispatchUidsChangedForObserver. */
  private void dispatch(int uid, boolean gone) {
    synchronized (observers) {
      for (int i = observers.beginBroadcast() - 1; i >= 0; i--) {
        Registration r = (Registration) observers.getBroadcastCookie(i);
        IUidObserver observer = observers.getBroadcastItem(i);
        if (r.uids != null && !r.uids.contains(uid)) continue;
        try {
          if (gone) {
            if ((r.which & UID_OBSERVER_GONE) != 0) observer.onUidGone(uid, false);
            r.lastStates.remove(uid);
            continue;
          }
          if ((r.which & UID_OBSERVER_ACTIVE) != 0) observer.onUidActive(uid);
          boolean report = false;
          if ((r.which & UID_OBSERVER_PROCSTATE) != 0) {
            report = true;
            if (r.cutpoint >= MIN_PROCESS_STATE) {
              int last = r.lastStates.getOrDefault(uid, PROCESS_STATE_UNKNOWN);
              if (last != PROCESS_STATE_UNKNOWN) report = last <= r.cutpoint != PROCESS_STATE_TOP <= r.cutpoint;
            }
          }
          report |= (r.which & UID_OBSERVER_CAPABILITY) != 0;
          if (report) {
            r.lastStates.put(uid, PROCESS_STATE_TOP);
            observer.onUidStateChanged(uid, PROCESS_STATE_TOP, 0, PROCESS_CAPABILITY_ALL);
          }
        } catch (RemoteException e) {
          // Its process is gone: the list drops it.
        }
      }
      observers.finishBroadcast();
    }
  }
}
