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
 *   <li>sync adapters are the application's (SyncAdaptersCache over its services) and their
 *       settings are kept for the run (SyncStorageEngine writes them to accounts.xml); requested
 *       syncs are not run (SyncManager would bind the adapter's service): nothing is ever
 *       active or pending;
 *   <li>the content cache (putCache, getCache) is kept per package and user, as ContentService
 *       does, without the package-removal receiver.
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
  private final PackageService packages;

  public ContentService(PackageService packages) {
    super(LocalPermissionEnforcer.INSTANCE);
    this.packages = packages;
    packages.changes.onAnyChange(() -> {  // RegisteredServicesCache's receiver: read again when asked for
      synchronized (this) {
        syncAdapters = null;
      }
    });
  }

  // --- Sync adapters (SyncAdaptersCache) and their settings (SyncStorageEngine) -------------

  private static final String SYNC_ADAPTER_INTENT = "android.content.SyncAdapter";
  private static final String SYNC_ADAPTER_META_DATA = "android.content.SyncAdapter";
  private static final String SYNC_ADAPTER_TAG = "sync-adapter";
  /** SyncStorageEngine.AuthorityInfo.NOT_SYNCABLE and NOT_INITIALIZED. */
  private static final int NOT_SYNCABLE = 0;
  private static final int NOT_INITIALIZED = -1;

  private List<android.content.SyncAdapterType> syncAdapters;
  /** SyncStorageEngine's mMasterSyncAutomatically (config_syncstorageengine_masterSyncAutomatically: true). */
  private boolean masterSync = true;
  /** AuthorityInfo.enabled and syncable, by "account type/name/authority". */
  private final Map<String, Boolean> syncAutomatically = new java.util.HashMap<>();
  private final Map<String, Integer> syncable = new java.util.HashMap<>();
  private final List<android.content.ISyncStatusObserver> statusListeners = new ArrayList<>();
  /** ContentService.mCache: by user, then package, then URI. */
  private final Map<String, android.os.Bundle> cache = new java.util.HashMap<>();

  /**
   * RegisteredServicesCache.generateServicesMap and SyncAdaptersCache.parseServiceAttributes: the
   * &lt;sync-adapter&gt; of each service answering android.content.SyncAdapter, in the resources of
   * its package, reached through the system context (there from the start, as in AOSP; this
   * process's Application may not be made yet).
   */
  private synchronized List<android.content.SyncAdapterType> syncAdapters() {
    if (syncAdapters != null) return syncAdapters;
    List<android.content.pm.ServiceInfo> services = packages.servicesForAction(SYNC_ADAPTER_INTENT);
    List<android.content.SyncAdapterType> out = new ArrayList<>();
    if (services.isEmpty()) {
      syncAdapters = out;
      return out;
    }
    Object context = android.app.ActivityThread.currentSystemContext();
    Object system = aa.host.Reflect.callStatic(aa.host.Reflect.type("android.content.res.Resources"), "getSystem");
    // com.android.internal.R.styleable.SyncAdapter, read by attribute id.
    String[] names = {"contentAuthority", "accountType", "userVisible", "supportsUploading", "isAlwaysSyncable",
        "allowParallelSyncs", "settingsActivity"};
    int[] ids = new int[names.length];
    for (int i = 0; i < names.length; i++) {
      ids[i] = (Integer) aa.host.Reflect.call(system, "getIdentifier", names[i], "attr", "android");
    }
    int[] sorted = ids.clone();
    java.util.Arrays.sort(sorted);
    for (android.content.pm.ServiceInfo si : services) {
      if (si.metaData == null || !si.metaData.containsKey(SYNC_ADAPTER_META_DATA)) continue;
      int xml = si.metaData.getInt(SYNC_ADAPTER_META_DATA);
      if (xml == 0) continue;
      final Object res;
      try {
        res = aa.host.Reflect.call(aa.host.Reflect.call(context, "createPackageContext", si.packageName, 0), "getResources");
      } catch (RuntimeException e) {
        System.err.println("W/SyncAdapters: Unable to load resources for package " + si.packageName + ": " + e);
        continue;
      }
      org.xmlpull.v1.XmlPullParser parser = (org.xmlpull.v1.XmlPullParser) aa.host.Reflect.call(res, "getXml", xml);
      try {
        int event = parser.next();
        while (event != 1 /* END_DOCUMENT */ && event != 2 /* START_TAG */) {
          event = parser.next();
        }
        if (!SYNC_ADAPTER_TAG.equals(parser.getName())) {
          System.err.println("W/PackageManager: Meta-data does not start with " + SYNC_ADAPTER_TAG + " tag");
          continue;
        }
        Object sa = aa.host.Reflect.call(res, "obtainAttributes", parser, sorted);
        try {
          String authority = (String) aa.host.Reflect.call(sa, "getString", at(sorted, ids[0]));
          String accountType = (String) aa.host.Reflect.call(sa, "getString", at(sorted, ids[1]));
          if (authority == null || authority.isEmpty() || accountType == null || accountType.isEmpty()) continue;
          out.add(new android.content.SyncAdapterType(authority, accountType,
              (Boolean) aa.host.Reflect.call(sa, "getBoolean", at(sorted, ids[2]), true),
              (Boolean) aa.host.Reflect.call(sa, "getBoolean", at(sorted, ids[3]), true),
              (Boolean) aa.host.Reflect.call(sa, "getBoolean", at(sorted, ids[4]), false),
              (Boolean) aa.host.Reflect.call(sa, "getBoolean", at(sorted, ids[5]), false),
              (String) aa.host.Reflect.call(sa, "getString", at(sorted, ids[6])), si.packageName));
        } finally {
          aa.host.Reflect.call(sa, "recycle");
        }
      } catch (org.xmlpull.v1.XmlPullParserException | java.io.IOException e) {
        System.err.println("W/PackageManager: Unable to load resources for pacakge " + si.packageName + ": " + e);
      } finally {
        aa.host.Reflect.call(parser, "close");
      }
    }
    syncAdapters = out;
    return out;
  }

  private static int at(int[] sorted, int id) {
    return java.util.Arrays.binarySearch(sorted, id);
  }

  private android.content.SyncAdapterType adapter(String accountType, String authority) {
    for (android.content.SyncAdapterType t : syncAdapters()) {
      if (t.authority.equals(authority) && t.accountType.equals(accountType)) return t;
    }
    return null;
  }

  /** Context.enforceCallingOrSelfPermission, as ContentService calls it. */
  private void enforce(String permission, String message) {
    int uid = Binder.getCallingUid();
    if (uid == 0 || uid == 1000 || packages.checkUidPermission(permission, uid) == 0) return;
    throw new SecurityException(message + ": Neither user " + uid + " nor current process has " + permission + ".");
  }

  private static final String READ_SETTINGS = "android.permission.READ_SYNC_SETTINGS";
  private static final String WRITE_SETTINGS = "android.permission.WRITE_SYNC_SETTINGS";
  private static final String READ_STATS = "android.permission.READ_SYNC_STATS";

  private static String key(android.accounts.Account account, String authority) {
    return account.type + "/" + account.name + "/" + authority;
  }

  public android.content.SyncAdapterType[] getSyncAdapterTypes() {
    return getSyncAdapterTypesAsUser(USER_OWNER);
  }

  public android.content.SyncAdapterType[] getSyncAdapterTypesAsUser(int userId) {
    return syncAdapters().toArray(new android.content.SyncAdapterType[0]);
  }

  public String[] getSyncAdapterPackagesForAuthorityAsUser(String authority, int userId) {
    List<String> out = new ArrayList<>();
    for (android.content.SyncAdapterType t : syncAdapters()) {
      if (t.authority.equals(authority) && !out.contains(t.getPackageName())) out.add(t.getPackageName());
    }
    return out.toArray(new String[0]);
  }

  public String getSyncAdapterPackageAsUser(String accountType, String authority, int userId) {
    android.content.SyncAdapterType t = adapter(accountType, authority);
    return t == null ? null : t.getPackageName();
  }

  public boolean getMasterSyncAutomatically() {
    return getMasterSyncAutomaticallyAsUser(USER_OWNER);
  }

  public boolean getMasterSyncAutomaticallyAsUser(int userId) {
    enforce(READ_SETTINGS, "no permission to read the sync settings");
    return masterSync;
  }

  public void setMasterSyncAutomatically(boolean flag) {
    setMasterSyncAutomaticallyAsUser(flag, USER_OWNER);
  }

  public void setMasterSyncAutomaticallyAsUser(boolean flag, int userId) {
    enforce(WRITE_SETTINGS, "no permission to write the sync settings");
    masterSync = flag;
  }

  /** SyncStorageEngine.getSyncAutomatically: false until set (SYNC_ENABLED_DEFAULT). */
  public boolean getSyncAutomatically(android.accounts.Account account, String providerName) {
    return getSyncAutomaticallyAsUser(account, providerName, USER_OWNER);
  }

  public synchronized boolean getSyncAutomaticallyAsUser(android.accounts.Account account, String providerName,
      int userId) {
    enforce(READ_SETTINGS, "no permission to read the sync settings");
    if (account == null || providerName == null) return false;
    return syncAutomatically.getOrDefault(key(account, providerName), false);
  }

  public void setSyncAutomatically(android.accounts.Account account, String providerName, boolean sync) {
    setSyncAutomaticallyAsUser(account, providerName, sync, USER_OWNER);
  }

  public synchronized void setSyncAutomaticallyAsUser(android.accounts.Account account, String providerName,
      boolean sync, int userId) {
    enforce(WRITE_SETTINGS, "no permission to write the sync settings");
    if (account == null || providerName == null) throw new IllegalArgumentException("Account and authority must be non-null");
    syncAutomatically.put(key(account, providerName), sync);
  }

  /**
   * SyncManager.computeSyncable: not syncable without an adapter for the account type and
   * authority; otherwise the value set, or 1 for an adapter always syncable, else
   * NOT_INITIALIZED.
   */
  public int getIsSyncable(android.accounts.Account account, String providerName) {
    return getIsSyncableAsUser(account, providerName, USER_OWNER);
  }

  public synchronized int getIsSyncableAsUser(android.accounts.Account account, String providerName, int userId) {
    enforce(READ_SETTINGS, "no permission to read the sync settings");
    if (account == null || providerName == null) return NOT_SYNCABLE;
    android.content.SyncAdapterType t = adapter(account.type, providerName);
    if (t == null) return NOT_SYNCABLE;
    Integer set = syncable.get(key(account, providerName));
    if (set != null) return set;
    return t.isAlwaysSyncable() ? 1 : NOT_INITIALIZED;
  }

  public void setIsSyncable(android.accounts.Account account, String providerName, int syncable) {
    setIsSyncableAsUser(account, providerName, syncable, USER_OWNER);
  }

  public synchronized void setIsSyncableAsUser(android.accounts.Account account, String providerName, int value,
      int userId) {
    enforce(WRITE_SETTINGS, "no permission to write the sync settings");
    if (account == null || providerName == null) throw new IllegalArgumentException("Account and authority must be non-null");
    syncable.put(key(account, providerName), value > 1 ? 1 : value < -1 ? NOT_INITIALIZED : value);
  }

  /** Requested syncs are accepted and not run (no SyncManager): nothing becomes active. */
  public void requestSync(android.accounts.Account account, String authority, android.os.Bundle extras,
      String callingPackage) {}

  public void sync(android.content.SyncRequest request, String callingPackage) {}

  public void syncAsUser(android.content.SyncRequest request, int userId, String callingPackage) {}

  public void cancelSync(android.accounts.Account account, String authority, android.content.ComponentName cname) {}

  public void cancelSyncAsUser(android.accounts.Account account, String authority, android.content.ComponentName cname,
      int userId) {}

  public void cancelRequest(android.content.SyncRequest request) {}

  public List getPeriodicSyncs(android.accounts.Account account, String providerName,
      android.content.ComponentName cname) {
    enforce(READ_SETTINGS, "no permission to read the sync settings");
    return new ArrayList<>();
  }

  public void addPeriodicSync(android.accounts.Account account, String providerName, android.os.Bundle extras,
      long pollFrequency) {
    enforce(WRITE_SETTINGS, "no permission to write the sync settings");}

  public void removePeriodicSync(android.accounts.Account account, String providerName, android.os.Bundle extras) {
    enforce(WRITE_SETTINGS, "no permission to write the sync settings");}

  public List getCurrentSyncs() {
    return getCurrentSyncsAsUser(USER_OWNER);
  }

  public List getCurrentSyncsAsUser(int userId) {
    enforce(READ_STATS, "no permission to read the sync stats");
    return new ArrayList<>();
  }

  public boolean isSyncActive(android.accounts.Account account, String authority, android.content.ComponentName cname) {
    enforce(READ_STATS, "no permission to read the sync stats");
    return false;
  }

  public boolean isSyncPending(android.accounts.Account account, String authority, android.content.ComponentName cname) {
    return isSyncPendingAsUser(account, authority, cname, USER_OWNER);
  }

  public boolean isSyncPendingAsUser(android.accounts.Account account, String authority,
      android.content.ComponentName cname, int userId) {
    enforce(READ_STATS, "no permission to read the sync stats");
    return false;
  }

  /** No sync has run: SyncStorageEngine.getStatusByAuthority finds no status. */
  public android.content.SyncStatusInfo getSyncStatus(android.accounts.Account account, String authority,
      android.content.ComponentName cname) {
    return getSyncStatusAsUser(account, authority, cname, USER_OWNER);
  }

  public android.content.SyncStatusInfo getSyncStatusAsUser(android.accounts.Account account, String authority,
      android.content.ComponentName cname, int userId) {
    enforce(READ_STATS, "no permission to read the sync stats");
    return null;
  }

  public synchronized void addStatusChangeListener(int mask, android.content.ISyncStatusObserver callback) {
    if (callback != null) statusListeners.add(callback);
  }

  public synchronized void removeStatusChangeListener(android.content.ISyncStatusObserver callback) {
    statusListeners.remove(callback);
  }

  /** ContentService.putCache: a null value removes the entry. */
  public synchronized void putCache(String packageName, Uri key, android.os.Bundle value, int userId) {
    enforce("android.permission.CACHE_CONTENT", "ContentService");
    String k = userId + "/" + packageName + "/" + key;
    if (value == null) cache.remove(k);
    else cache.put(k, value);
  }

  public synchronized android.os.Bundle getCache(String packageName, Uri key, int userId) {
    enforce("android.permission.CACHE_CONTENT", "ContentService");
    return cache.get(userId + "/" + packageName + "/" + key);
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
   * another user need INTERACT_ACROSS_USERS_FULL, which packages of the image hold (the telephony
   * provider notifies all users). All the users are user 0.
   */
  private int handleIncomingUser(Uri uri, int uid, int userId) {
    if (userId == USER_CURRENT) {
      userId = USER_OWNER;
    }
    if (userId == USER_ALL) {
      if (uid == 0 || uid == 1000
          || packages.checkUidPermission("android.permission.INTERACT_ACROSS_USERS_FULL", uid) == 0) {
        return USER_OWNER;
      }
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
