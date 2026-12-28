package aa.host.services;

import android.app.ContentProviderHolder;
import android.content.IContentProvider;
import android.content.pm.ProviderInfo;
import android.os.Binder;
import android.os.IBinder;
import java.util.ArrayList;
import java.util.HashMap;
import java.util.List;
import java.util.Map;

/**
 * The content providers the processes publish, and who uses them (ContentProviderHelper,
 * ContentProviderRecord and ContentProviderConnection of android-17.0.0_r1).
 *
 * <p>Each client process has one connection to a provider, with the number of its stable and
 * unstable references: ActivityThread keeps its own counts and tells the first and the last
 * reference of each kind (refContentProvider), then the end (removeContentProvider). A provider
 * whose process dies is forgotten, so that the next request starts it again, and its clients are
 * told (IApplicationThread.unstableProviderDied), which makes them drop its binder.
 *
 * <p>One difference: Android kills a client that holds a stable reference on a provider that
 * died. Such a client is only told here, as an unstable one.
 */
final class ProviderRecords {
  /** ContentProviderHelper.CONTENT_PROVIDER_WAIT_TIMEOUT: how long a caller waits for a publication. */
  private static final long CONTENT_PROVIDER_WAIT_TIMEOUT = 20_000;
  /** decProviderCountLocked: a provider released then acquired again soon keeps its connection. */
  private static final long REMOVAL_DELAY = 5_000;
  /** ContentProviderRecord.MAX_RETRY_COUNT. */
  private static final int MAX_RETRY_COUNT = 3;

  /** ContentProviderRecord: a provider published by a process. */
  static final class Record {
    final ContentProviderHolder published;
    final int pid;
    final List<Connection> connections = new ArrayList<>();

    Record(ContentProviderHolder published, int pid) {
      this.published = published;
      this.pid = pid;
    }

    @Override
    public String toString() {
      return published.info.packageName + "/" + published.info.name;
    }
  }

  /** ContentProviderConnection: the references of one client process on a provider. */
  static final class Connection extends Binder {
    final Record provider;
    final int clientPid;
    private int stableCount, unstableCount;
    volatile boolean dead;

    Connection(Record provider, int clientPid, boolean stable) {
      this.provider = provider;
      this.clientPid = clientPid;
      if (stable) stableCount = 1;
      else unstableCount = 1;
    }

    synchronized int unstable() {
      return unstableCount;
    }

    synchronized int total() {
      return stableCount + unstableCount;
    }

    synchronized void increment(boolean stable) {
      if (stable) stableCount++;
      else unstableCount++;
    }

    synchronized int decrement(boolean stable) {
      if (stable) stableCount--;
      else unstableCount--;
      return stableCount + unstableCount;
    }

    /** ContentProviderConnection.adjustCounts. */
    synchronized void adjust(int stable, int unstable) {
      int newStable = stableCount + stable;
      if (newStable < 0) throw new IllegalStateException("stableCount < 0: " + newStable);
      int newUnstable = unstableCount + unstable;
      if (newUnstable < 0) throw new IllegalStateException("unstableCount < 0: " + newUnstable);
      if (newStable + newUnstable <= 0) {
        throw new IllegalStateException("ref counts can't go to zero here: stable=" + newStable + " unstable=" + newUnstable);
      }
      stableCount = newStable;
      unstableCount = newUnstable;
    }

    @Override
    public synchronized String toString() {
      return "ContentProviderConnection{" + provider + "->" + clientPid + " s" + stableCount + " u" + unstableCount
          + (dead ? " DEAD" : "") + "}";
    }
  }

  private final PackageService packages;
  private final ProcessList processes;
  /** mProviderMap, by authority. This object's monitor protects it and the connections' lists. */
  private final Map<String, Record> byAuthority = new HashMap<>();
  /** How many times each process (by key) died, for those who wait for a publication. */
  private final Map<String, Integer> deaths = new HashMap<>();

  ProviderRecords(PackageService packages, ProcessList processes) {
    this.packages = packages;
    this.processes = processes;
    processes.addPidDeathListener(this::processDied);
  }

  /**
   * publishContentProviders: the providers a process installed. Only those its uid declares (AMS
   * looks them up in the process's own list, mProviders).
   */
  synchronized void publish(List<?> providers, int uid, int pid) {
    for (Object o : providers) {
      ContentProviderHolder src = (ContentProviderHolder) o;
      if (src == null || src.info == null || src.provider == null || src.info.authority == null) continue;
      Record record = new Record(src, pid);
      for (String authority : src.info.authority.split(";")) {
        ProviderInfo declared = packages.providerForAuthority(authority, 0);
        if (declared == null || declared.applicationInfo.uid % 100000 != uid % 100000) {
          System.err.println("W/ActivityManager: uid " + uid + " publishes provider " + authority + " it does not declare");
          continue;
        }
        byAuthority.put(authority, record);
      }
    }
    notifyAll();
  }

  /**
   * getContentProviderImpl once the provider cannot run in the caller: its process is started if
   * needed (again if it dies before it publishes), the caller waits for the publication, then
   * takes a reference (incProviderCountLocked).
   */
  ContentProviderHolder acquire(String authority, ProviderInfo info, String process, boolean start, int clientPid,
      boolean stable) {
    long until = System.currentTimeMillis() + CONTENT_PROVIDER_WAIT_TIMEOUT;
    String key = processes.keyOf(process, info.packageName);
    for (int attempt = 0; attempt <= MAX_RETRY_COUNT; attempt++) {
      int seen;
      synchronized (this) {
        seen = deaths.getOrDefault(key, 0);
      }
      if (start) processes.whenAttached(process, info.packageName, () -> {}, null);
      synchronized (this) {
        while (!byAuthority.containsKey(authority) && deaths.getOrDefault(key, 0) == seen) {
          long left = until - System.currentTimeMillis();
          if (left <= 0) {
            System.err.println("W/ActivityManager: Timeout waiting for provider " + authority + " in process " + process);
            return null;
          }
          try {
            wait(left);
          } catch (InterruptedException e) {
            return null;
          }
        }
        Record record = byAuthority.get(authority);
        if (record == null) continue;  // it died: started again
        ContentProviderHolder holder = new ContentProviderHolder(info);
        holder.provider = record.published.provider;
        holder.connection = connect(record, clientPid, stable);
        return holder;
      }
    }
    System.err.println("W/ActivityManager: provider " + authority + ": process " + process + " keeps dying");
    return null;
  }

  /** incProviderCountLocked. */
  private Connection connect(Record record, int clientPid, boolean stable) {
    for (Connection c : record.connections) {
      if (c.clientPid == clientPid) {
        c.increment(stable);
        return c;
      }
    }
    Connection c = new Connection(record, clientPid, stable);
    record.connections.add(c);
    return c;
  }

  private static Connection connection(IBinder binder, String method) {
    if (binder == null) throw new NullPointerException("connection is null");
    if (!(binder instanceof Connection)) {
      throw new IllegalArgumentException(method + ": " + binder + " not a ContentProviderConnection");
    }
    return (Connection) binder;
  }

  /** ContentProviderHelper.refContentProvider: false once the provider is dead. */
  boolean ref(IBinder binder, int stable, int unstable) {
    Connection c = connection(binder, "refContentProvider");
    if (unstable <= 0 && c.unstable() <= 0) return false;
    c.adjust(stable, unstable);
    return !c.dead;
  }

  /** removeContentProvider: the last reference goes five seconds later (decProviderCountLocked). */
  void remove(IBinder binder, boolean stable) {
    Connection c = connection(binder, "removeContentProvider");
    synchronized (this) {
      if (c.total() > 1) {
        c.decrement(stable);
        return;
      }
    }
    SystemBackground.handler().postDelayed(() -> {
      synchronized (this) {
        if (c.decrement(stable) == 0) c.provider.connections.remove(c);
      }
    }, REMOVAL_DELAY);
  }

  /** unstableProviderDied: a client saw the provider's binder dead, maybe before its process's end is known. */
  void unstableDied(IBinder binder) {
    Connection c = connection(binder, "refContentProvider");  // the message of ContentProviderHelper too
    IContentProvider provider = c.provider.published.provider;
    if (provider.asBinder().pingBinder()) {
      System.err.println("W/ContentProviderHelper: unstableProviderDied: caller " + Binder.getCallingUid() + " says " + c
          + " died, but we don't agree");
      return;
    }
    // Android takes the whole process for dead; here its end is reported by the system that
    // started it: only the provider is forgotten meanwhile.
    List<Record> gone = new ArrayList<>();
    gone.add(c.provider);
    forget(gone);
  }

  /** The process's providers are forgotten, and its own references. */
  private void processDied(int pid, String key) {
    List<Record> gone = new ArrayList<>();
    synchronized (this) {
      deaths.merge(key, 1, Integer::sum);
      for (Record r : byAuthority.values()) {
        r.connections.removeIf(c -> c.clientPid == pid);
        if (r.pid == pid && !gone.contains(r)) gone.add(r);
      }
      notifyAll();
    }
    forget(gone);
  }

  /** removeDyingProviderLocked. */
  private void forget(List<Record> gone) {
    List<Connection> clients = new ArrayList<>();
    synchronized (this) {
      byAuthority.values().removeAll(gone);
      for (Record r : gone) {
        for (Connection c : r.connections) c.dead = true;
        clients.addAll(r.connections);
        r.connections.clear();
      }
    }
    // Without the lock: a client may live in this process.
    for (Connection c : clients) {
      Object thread = processes.threadOf(c.clientPid);
      if (thread == null) continue;
      try {
        ((android.app.IApplicationThread) thread).unstableProviderDied(c.provider.published.provider.asBinder());
      } catch (android.os.RemoteException e) {
        // The client is dying too.
      }
    }
  }
}
