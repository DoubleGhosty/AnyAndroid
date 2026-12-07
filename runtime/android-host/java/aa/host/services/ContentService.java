package aa.host.services;

import android.content.IContentService;
import android.database.IContentObserver;
import android.net.Uri;
import android.os.Binder;
import android.os.IBinder;
import android.os.RemoteException;
import java.util.ArrayList;
import java.util.LinkedHashMap;
import java.util.List;
import java.util.Map;
import java.util.Objects;

/**
 * The "content" service: content observers and change notifications, transcribed from
 * com.android.server.content.ContentService of android-17.0.0_r1 (ObserverNode,
 * ObserverCollector, handleIncomingUser).
 *
 * <p>Observers are kept in a tree keyed by the URI's authority then its path segments; a change
 * reaches the observers of its node, and those of its ancestors registered for descendants.
 * Notifications to one observer are grouped into one onChangeEtc call, as ObserverCollector does.
 *
 * <p>Differences from system_server, all from running a single application in one process:
 * <ul>
 *   <li>the application is the only process and is in the foreground, so notifications are
 *       always dispatched at once (system_server delays background observers by 10 s);
 *   <li>ActivityManagerInternal.checkContentProviderAccess is not made: providers of other
 *       packages do not run here, and refusing their URIs would break applications that observe
 *       them on a phone ("Failed to find provider" is also what AOSP tolerates below API 26);
 *   <li>observers live in this process: no linkToDeath, no leak detector;
 *   <li>no sync adapters and no content cache (getCache, putCache): those methods are not
 *       implemented and answer a neutral value, as the trace of the services shows.
 * </ul>
 */
public final class ContentService extends IContentService.Stub {
  /** UserHandle.USER_ALL and USER_CURRENT (android-17.0.0_r1). */
  private static final int USER_ALL = -1;
  private static final int USER_CURRENT = -2;
  /** The only user of AnyAndroid, also ActivityManager.getCurrentUser(). */
  private static final int USER_OWNER = 0;
  /** ContentResolver.NOTIFY_SKIP_NOTIFY_FOR_DESCENDANTS. */
  private static final int NOTIFY_SKIP_NOTIFY_FOR_DESCENDANTS = 1 << 1;

  private final ObserverNode root = new ObserverNode("");

  public ContentService() {
    super(LocalPermissionEnforcer.INSTANCE);
  }

  @Override
  public void registerContentObserver(Uri uri, boolean notifyForDescendants, IContentObserver observer,
      int userHandle, int targetSdkVersion) {
    if (observer == null || uri == null) {
      throw new IllegalArgumentException("You must pass a valid uri and observer");
    }
    int uid = Binder.getCallingUid();
    userHandle = handleIncomingUser(uri, uid, userHandle);
    synchronized (root) {
      root.addObserverLocked(uri, 0, observer, notifyForDescendants, uid, userHandle);
    }
  }

  @Override
  public void unregisterContentObserver(IContentObserver observer) {
    if (observer == null) {
      throw new IllegalArgumentException("You must pass a valid observer");
    }
    synchronized (root) {
      root.removeObserverLocked(observer);
    }
  }

  @Override
  public void notifyChange(Uri[] uris, IContentObserver observer, boolean observerWantsSelfNotifications,
      int flags, int userId, int targetSdkVersion, String callingPackage) {
    int uid = Binder.getCallingUid();
    Collector collector = new Collector();
    for (Uri uri : uris) {
      int resolvedUserId = handleIncomingUser(uri, uid, userId);
      synchronized (root) {
        root.collectObserversLocked(uri, countUriSegments(uri), 0, observer, observerWantsSelfNotifications,
            flags, resolvedUserId, collector);
      }
    }
    collector.dispatch();
  }

  /**
   * ContentService.handleIncomingUser for the single user 0: USER_CURRENT is user 0; USER_ALL and
   * another user need INTERACT_ACROSS_USERS_FULL, which an application never holds.
   */
  private static int handleIncomingUser(Uri uri, int uid, int userId) {
    if (userId == USER_CURRENT) {
      userId = USER_OWNER;
    }
    if (userId == USER_ALL) {
      throw new SecurityException("No access to " + uri + ": Neither user " + uid
          + " nor current process has android.permission.INTERACT_ACROSS_USERS_FULL.");
    } else if (userId < 0) {
      throw new IllegalArgumentException("Invalid user: " + userId);
    } else if (userId != USER_OWNER) {
      throw new SecurityException("No access to " + uri + ": neither user " + uid
          + " nor current process has android.permission.INTERACT_ACROSS_USERS_FULL or "
          + "android.permission.INTERACT_ACROSS_USERS");
    }
    return userId;
  }

  static String getUriSegment(Uri uri, int index) {
    if (uri == null) {
      return null;
    }
    return index == 0 ? uri.getAuthority() : uri.getPathSegments().get(index - 1);
  }

  static int countUriSegments(Uri uri) {
    return uri == null ? 0 : uri.getPathSegments().size() + 1;
  }

  /** ContentService.ObserverCollector: the URIs of one notification, grouped per observer. */
  private static final class Collector {
    private final Map<Key, List<Uri>> collected = new LinkedHashMap<>();

    private static final class Key {
      final IContentObserver observer;
      final int uid;
      final boolean selfChange;
      final int flags;
      final int userId;

      Key(IContentObserver observer, int uid, boolean selfChange, int flags, int userId) {
        this.observer = observer;
        this.uid = uid;
        this.selfChange = selfChange;
        this.flags = flags;
        this.userId = userId;
      }

      @Override
      public boolean equals(Object o) {
        if (!(o instanceof Key)) {
          return false;
        }
        Key other = (Key) o;
        return Objects.equals(observer, other.observer) && uid == other.uid && selfChange == other.selfChange
            && flags == other.flags && userId == other.userId;
      }

      @Override
      public int hashCode() {
        return Objects.hash(observer, uid, selfChange, flags, userId);
      }
    }

    void collect(IContentObserver observer, int uid, boolean selfChange, Uri uri, int flags, int userId) {
      collected.computeIfAbsent(new Key(observer, uid, selfChange, flags, userId), k -> new ArrayList<>()).add(uri);
    }

    /** The application is in the foreground: every notification is dispatched at once. */
    void dispatch() {
      for (Map.Entry<Key, List<Uri>> e : collected.entrySet()) {
        Key key = e.getKey();
        try {
          key.observer.onChangeEtc(key.selfChange, e.getValue().toArray(new Uri[0]), key.flags, key.userId);
        } catch (RemoteException ignored) {
          // As in ContentService: an observer that went away is skipped.
        }
      }
    }
  }

  /** ContentService.ObserverNode: one segment of the URIs (the authority, then the path). */
  private static final class ObserverNode {
    private static final class Entry {
      final IContentObserver observer;
      final int uid;
      final boolean notifyForDescendants;
      final int userHandle;

      Entry(IContentObserver observer, boolean notifyForDescendants, int uid, int userHandle) {
        this.observer = observer;
        this.notifyForDescendants = notifyForDescendants;
        this.uid = uid;
        this.userHandle = userHandle;
      }
    }

    private final String name;
    private final ArrayList<ObserverNode> children = new ArrayList<>();
    private final ArrayList<Entry> observers = new ArrayList<>();

    ObserverNode(String name) {
      this.name = name;
    }

    void addObserverLocked(Uri uri, int index, IContentObserver observer, boolean notifyForDescendants, int uid,
        int userHandle) {
      if (index == countUriSegments(uri)) {
        observers.add(new Entry(observer, notifyForDescendants, uid, userHandle));
        return;
      }
      String segment = getUriSegment(uri, index);
      if (segment == null) {
        throw new IllegalArgumentException("Invalid Uri (" + uri + ") used for observer");
      }
      for (ObserverNode node : children) {
        if (node.name.equals(segment)) {
          node.addObserverLocked(uri, index + 1, observer, notifyForDescendants, uid, userHandle);
          return;
        }
      }
      ObserverNode node = new ObserverNode(segment);
      children.add(node);
      node.addObserverLocked(uri, index + 1, observer, notifyForDescendants, uid, userHandle);
    }

    /** True when this node is left without observers nor children. */
    boolean removeObserverLocked(IContentObserver observer) {
      for (int i = 0; i < children.size(); i++) {
        if (children.get(i).removeObserverLocked(observer)) {
          children.remove(i);
          i--;
        }
      }
      IBinder binder = observer.asBinder();
      for (int i = 0; i < observers.size(); i++) {
        if (observers.get(i).observer.asBinder() == binder) {
          observers.remove(i);
          break;
        }
      }
      return children.isEmpty() && observers.isEmpty();
    }

    private void collectMyObserversLocked(Uri uri, boolean leaf, IContentObserver observer,
        boolean observerWantsSelfNotifications, int flags, int targetUserHandle, Collector collector) {
      IBinder observerBinder = observer == null ? null : observer.asBinder();
      for (Entry entry : observers) {
        boolean selfChange = entry.observer.asBinder() == observerBinder;
        if (selfChange && !observerWantsSelfNotifications) {
          continue;
        }
        if (targetUserHandle == USER_ALL || entry.userHandle == USER_ALL || targetUserHandle == entry.userHandle) {
          if (leaf) {
            // At the leaf, every observer is told, unless the sender will send a more specific URI
            // to those watching descendants.
            if ((flags & NOTIFY_SKIP_NOTIFY_FOR_DESCENDANTS) != 0 && entry.notifyForDescendants) {
              continue;
            }
          } else if (!entry.notifyForDescendants) {
            continue;
          }
          collector.collect(entry.observer, entry.uid, selfChange, uri, flags, targetUserHandle);
        }
      }
    }

    void collectObserversLocked(Uri uri, int segmentCount, int index, IContentObserver observer,
        boolean observerWantsSelfNotifications, int flags, int targetUserHandle, Collector collector) {
      String segment = null;
      if (index >= segmentCount) {
        collectMyObserversLocked(uri, true, observer, observerWantsSelfNotifications, flags, targetUserHandle,
            collector);
      } else {
        segment = getUriSegment(uri, index);
        collectMyObserversLocked(uri, false, observer, observerWantsSelfNotifications, flags, targetUserHandle,
            collector);
      }
      for (ObserverNode node : children) {
        if (segment == null || node.name.equals(segment)) {
          node.collectObserversLocked(uri, segmentCount, index + 1, observer, observerWantsSelfNotifications,
              flags, targetUserHandle, collector);
          if (segment != null) {
            break;
          }
        }
      }
    }
  }
}
