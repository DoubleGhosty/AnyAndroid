package aa.host.services;

import java.util.ArrayList;
import java.util.HashMap;
import java.util.HashSet;
import java.util.List;
import java.util.Map;
import java.util.Set;

/**
 * The processes of the application other than its first one (ProcessList of
 * ActivityManagerService, ADR-011): each android:process of its components is a process of its
 * own, started on demand (startProcessLocked), which attaches with its IApplicationThread
 * (attachApplicationLocked); the work waiting for it then runs. A process that dies is forgotten:
 * the next request starts it again. A process of another package (ADR-012: a system application
 * of the image) is started with that package's APK, read from the image, and its uid.
 *
 * <p>A process is known by its name and uid (ProcessRecord, ADR-012 M1 bis): two packages may
 * use the same process name under different uids (Contacts and ContactsProvider:
 * android.process.acore), and each then gets its own. Its key here is {@link #key}; its name is
 * still the Android one (Application.getProcessName).
 */
final class ProcessList {
  private final PackageService packages;
  /** The package of each process (by key). */
  private final Map<String, String> packageOf = new HashMap<>();

  private final Map<String, Object> threads = new HashMap<>();
  private final Map<Integer, String> keys = new HashMap<>();
  private final Map<String, List<Runnable>> waiting = new HashMap<>();
  private final Map<String, List<Runnable>> failures = new HashMap<>();
  private final Set<String> starting = new HashSet<>();
  private final List<java.util.function.Consumer<String>> deathListeners = new ArrayList<>();
  private java.util.function.Consumer<String> attachListener;
  private java.util.function.IntConsumer uidAttachListener;

  ProcessList(PackageService packages) {
    this.packages = packages;
    aa.host.Processes.onDeath = this::died;
  }

  /** The key of the process `name` of the uid `uid` (ProcessRecord: process name and uid). */
  static String key(String name, int uid) {
    return name + "#" + (uid % 100000);
  }

  /** The Android name of the process of `key`. */
  static String nameOf(String key) {
    return key.substring(0, key.lastIndexOf('#'));
  }

  /** The key of the process `name` of the package `packageName` (null: the application's). */
  String keyOf(String name, String packageName) {
    String pkg = packageName != null ? packageName : packages.packageName();
    android.content.pm.ApplicationInfo ai = packages.getApplicationInfo(pkg, 0, 0);
    return key(name, ai != null ? ai.uid : 0);
  }

  /** The package whose process `key` is (the application's when none was recorded). */
  synchronized String packageOf(String key) {
    String p = packageOf.get(key);
    return p != null ? p : packages.packageName();
  }

  /** The IApplicationThread of the application's process `name`, null if it is not attached. */
  Object thread(String name) {
    return thread(name, null);
  }

  /** The IApplicationThread of the process `name` of `packageName`, null if it is not attached. */
  Object thread(String name, String packageName) {
    String key = keyOf(name, packageName);
    synchronized (this) {
      return threads.get(key);
    }
  }

  /** Runs `work` once the application's process `name` is attached, starting it if needed. */
  void whenAttached(String name, Runnable work) {
    whenAttached(name, work, null);
  }

  /** The same; `failed` runs instead if the process cannot be started (startProcessLocked failed). */
  void whenAttached(String name, Runnable work, Runnable failed) {
    whenAttached(name, null, work, failed);
  }

  /** The same for a process of the package `packageName` (null: the application's). */
  void whenAttached(String name, String packageName, Runnable work, Runnable failed) {
    String pkg = packageName != null ? packageName : packages.packageName();
    String key = keyOf(name, pkg);
    boolean launch;
    synchronized (this) {
      packageOf.putIfAbsent(key, pkg);
      if (!threads.containsKey(key)) {
        waiting.computeIfAbsent(key, n -> new ArrayList<>()).add(work);
        if (failed != null) failures.computeIfAbsent(key, n -> new ArrayList<>()).add(failed);
        launch = starting.add(key);
        if (launch) packageOf.put(key, pkg);  // ProcessRecord.info: whoever it is started for, this time
        work = null;
      } else {
        launch = false;
      }
    }
    if (work != null) {
      work.run();
      return;
    }
    if (!launch) return;
    launch(key);
  }

  /** startProcessLocked, on a thread of its own (the start waits for the new process's link). */
  private void launch(String key) {
    String name = nameOf(key);
    Thread t = new Thread(() -> {
      try {
        String owner = packageOf(key);
        int pid;
        if (packages.ours(owner)) {
          System.err.println("I/ActivityManager: Start proc " + name + " for service");
          pid = aa.host.Processes.start(name, null);
        } else {
          // startProcessLocked for another package: its APK (from the image, or installed) and its uid.
          android.content.pm.ApplicationInfo ai = packages.getApplicationInfo(owner, 0, 0);
          System.err.println("I/ActivityManager: Start proc " + name + " for " + owner + " (uid " + ai.uid + ")");
          // An application installed at run time: its APK in the shared /data/app (data:).
          String source = packages.isInstalled(owner) ? "data:" + ai.sourceDir : "image:" + ai.sourceDir;
          pid = aa.host.Processes.start(name, null, source, ai.uid);
        }
        // Its pid is known from now on: a death before it attaches is seen too.
        boolean stopped;
        synchronized (this) {
          keys.put(pid, key);
          stopped = !starting.contains(key) && !threads.containsKey(key);
        }
        if (stopped) end(pid);  // its package was stopped while it was being started
      } catch (RuntimeException e) {
        System.err.println("W/ActivityManager: [AnyAndroid] processus " + name + " non démarré : " + e.getMessage());
        List<Runnable> onFailure;
        synchronized (this) {
          starting.remove(key);
          waiting.remove(key);
          onFailure = failures.remove(key);
        }
        if (onFailure != null) for (Runnable r : onFailure) r.run();
      }
    }, "ProcessStart:" + name);
    t.setDaemon(true);
    t.start();
  }

  /**
   * killPackageProcessesLSP, of a package that leaves: what waits for one of its processes fails, those it has end, and so do
   * `others`. Of a uid `shared` with other packages, only the processes started for this one or named by its components.
   */
  void kill(String packageName, int uid, Set<String> names, boolean shared, java.util.Collection<Integer> others) {
    List<Runnable> onFailure = new ArrayList<>();
    Set<Integer> pids = new HashSet<>(others);
    synchronized (this) {
      java.util.function.Predicate<String> its = key -> uidOf(key) == uid % 100000
          && (!shared || packageName.equals(packageOf.get(key)) || names.contains(nameOf(key)));
      for (String key : new ArrayList<>(starting)) {
        if (!its.test(key)) continue;
        starting.remove(key);
        waiting.remove(key);
        List<Runnable> failed = failures.remove(key);
        if (failed != null) onFailure.addAll(failed);
      }
      for (Map.Entry<Integer, String> e : keys.entrySet()) if (its.test(e.getValue())) pids.add(e.getKey());
    }
    for (Runnable r : onFailure) r.run();
    for (int pid : pids) if (pid != android.os.Process.myPid()) end(pid);
  }

  private void end(int pid) {
    if (aa.host.Processes.kill(pid)) return;
    synchronized (this) {
      keys.remove(pid);  // it had already ended, which was told before its pid was known here
    }
  }

  /** attachApplicationLocked: the process `key` (pid) is attached; its waiting work runs. */
  void attached(int pid, String key, Object thread) {
    List<Runnable> run;
    synchronized (this) {
      threads.put(key, thread);
      keys.put(pid, key);
      starting.remove(key);
      run = waiting.remove(key);
      failures.remove(key);
    }
    if (run != null) for (Runnable r : run) r.run();
    if (attachListener != null) attachListener.accept(packageOf(key));
    if (uidAttachListener != null) uidAttachListener.accept(uidOf(key));
  }

  /** Told the uid of each process that attaches; set before any process starts. */
  void setUidAttachListener(java.util.function.IntConsumer listener) {
    uidAttachListener = listener;
  }

  /** Told the package of each process that attaches; set before any process starts. */
  void setAttachListener(java.util.function.Consumer<String> listener) {
    attachListener = listener;
  }

  /** Listeners of process deaths: they get the process's key ({@link #key}). */
  synchronized void addDeathListener(java.util.function.Consumer<String> listener) {
    deathListeners.add(listener);
  }

  /** Told the pid and key of each process that dies, attached or not, before the other listeners. */
  interface PidDeathListener {
    void died(int pid, String key);
  }

  private final List<PidDeathListener> pidDeathListeners = new ArrayList<>();

  synchronized void addPidDeathListener(PidDeathListener listener) {
    pidDeathListeners.add(listener);
  }

  /** The IApplicationThread of the process `pid`: a child, or this one (null if not attached). */
  Object threadOf(int pid) {
    if (pid == android.os.Process.myPid()) return ActivityTaskService.sApplicationThread;
    synchronized (this) {
      String key = keys.get(pid);
      return key == null ? null : threads.get(key);
    }
  }

  /** The pid of the process of `key`, once it is started; 0 if none. */
  synchronized int pidOf(String key) {
    for (Map.Entry<Integer, String> e : keys.entrySet()) if (e.getValue().equals(key)) return e.getKey();
    return 0;
  }

  /** The key of the process `pid`, null if it is not one of the children. */
  synchronized String keyOf(int pid) {
    return keys.get(pid);
  }

  /** The processes of a uid, attached or about to be. */
  synchronized java.util.List<Integer> pidsOf(int uid) {
    java.util.List<Integer> out = new java.util.ArrayList<>();
    for (Map.Entry<Integer, String> e : keys.entrySet()) if (uidOf(e.getValue()) == uid % 100000) out.add(e.getKey());
    return out;
  }

  /** The IApplicationThread of each attached process. */
  synchronized List<Object> threads() {
    return new ArrayList<>(threads.values());
  }

  /** The attached processes of a uid: pid to key. */
  synchronized Map<Integer, String> attachedOf(int uid) {
    Map<Integer, String> out = new java.util.TreeMap<>();
    for (Map.Entry<Integer, String> e : keys.entrySet()) {
      if (threads.containsKey(e.getValue()) && uidOf(e.getValue()) == uid % 100000) out.put(e.getKey(), e.getValue());
    }
    return out;
  }

  /** The uid of the process of `key`. */
  static int uidOf(String key) {
    return Integer.parseInt(key.substring(key.lastIndexOf('#') + 1));
  }

  /** appDiedLocked: the process is forgotten, its components' records are told. */
  private void died(int pid) {
    String key;
    boolean wasAttached;
    boolean relaunch = false;
    List<java.util.function.Consumer<String>> listeners;
    List<PidDeathListener> pidListeners;
    synchronized (this) {
      key = keys.remove(pid);
      if (key == null) return;
      wasAttached = threads.remove(key) != null;
      if (!wasAttached && starting.contains(key)) {
        // Died while starting (before attachApplication), as GmsCore does when it restarts
        // itself: the work waiting for it would wait forever; the process is started again.
        List<Runnable> pending = waiting.get(key);
        relaunch = pending != null && !pending.isEmpty();
        if (!relaunch) starting.remove(key);
      }
      listeners = new ArrayList<>(deathListeners);
      pidListeners = new ArrayList<>(pidDeathListeners);
    }
    System.err.println("I/ActivityManager: Process " + nameOf(key) + " (pid " + pid + ") has died"
        + (wasAttached ? "" : " before attaching"));
    for (PidDeathListener l : pidListeners) l.died(pid, key);
    if (relaunch) launch(key);
    if (wasAttached) for (java.util.function.Consumer<String> l : listeners) l.accept(key);
  }
}
