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
 */
final class ProcessList {
  private final PackageService packages;
  /** The package of each process started for another package (absent: the application's). */
  private final Map<String, String> packageOf = new HashMap<>();

  private final Map<String, Object> threads = new HashMap<>();
  private final Map<Integer, String> names = new HashMap<>();
  private final Map<String, List<Runnable>> waiting = new HashMap<>();
  private final Map<String, List<Runnable>> failures = new HashMap<>();
  private final Set<String> starting = new HashSet<>();
  private final List<java.util.function.Consumer<String>> deathListeners = new ArrayList<>();

  ProcessList(PackageService packages) {
    this.packages = packages;
    aa.host.Processes.onDeath = this::died;
  }

  /** Whether a process of that package (not the application's) is attached or starting. */
  synchronized boolean runsPackage(String packageName) {
    for (Map.Entry<String, String> e : packageOf.entrySet()) {
      if (e.getValue().equals(packageName) && (threads.containsKey(e.getKey()) || starting.contains(e.getKey()))) {
        return true;
      }
    }
    return false;
  }

  /** The package whose process `name` is (the application's when none was given). */
  synchronized String packageOf(String name) {
    String p = packageOf.get(name);
    return p != null ? p : packages.packageName();
  }

  /** The IApplicationThread of the process `name`, null if it is not attached. */
  synchronized Object thread(String name) {
    return threads.get(name);
  }

  /** Runs `work` once the process `name` is attached, starting it if needed. */
  void whenAttached(String name, Runnable work) {
    whenAttached(name, work, null);
  }

  /** The same; `failed` runs instead if the process cannot be started (startProcessLocked failed). */
  void whenAttached(String name, Runnable work, Runnable failed) {
    whenAttached(name, null, work, failed);
  }

  /** The same for a process of the package `packageName` (null: the application's). */
  void whenAttached(String name, String packageName, Runnable work, Runnable failed) {
    boolean launch;
    synchronized (this) {
      if (packageName != null && !packages.ours(packageName)) packageOf.put(name, packageName);
      if (!threads.containsKey(name)) {
        waiting.computeIfAbsent(name, n -> new ArrayList<>()).add(work);
        if (failed != null) failures.computeIfAbsent(name, n -> new ArrayList<>()).add(failed);
        launch = starting.add(name);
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
    launch(name);
  }

  /** startProcessLocked, on a thread of its own (the start waits for the new process's link). */
  private void launch(String name) {
    Thread t = new Thread(() -> {
      try {
        String owner = packageOf(name);
        int pid;
        if (packages.ours(owner)) {
          System.err.println("I/ActivityManager: Start proc " + name + " for service");
          pid = aa.host.Processes.start(name, null);
        } else {
          // startProcessLocked for another package: its APK (from the image) and its uid.
          android.content.pm.ApplicationInfo ai = packages.getApplicationInfo(owner, 0, 0);
          System.err.println("I/ActivityManager: Start proc " + name + " for " + owner + " (uid " + ai.uid + ")");
          pid = aa.host.Processes.start(name, null, "image:" + ai.sourceDir, ai.uid);
        }
        // Its pid is known from now on: a death before it attaches is seen too.
        synchronized (this) {
          names.put(pid, name);
        }
      } catch (RuntimeException e) {
        System.err.println("W/ActivityManager: [AnyAndroid] processus " + name + " non démarré : " + e.getMessage());
        List<Runnable> onFailure;
        synchronized (this) {
          starting.remove(name);
          waiting.remove(name);
          onFailure = failures.remove(name);
        }
        if (onFailure != null) for (Runnable r : onFailure) r.run();
      }
    }, "ProcessStart:" + name);
    t.setDaemon(true);
    t.start();
  }

  /** attachApplicationLocked: the process `name` (pid) is attached; its waiting work runs. */
  void attached(int pid, String name, Object thread) {
    List<Runnable> run;
    synchronized (this) {
      threads.put(name, thread);
      names.put(pid, name);
      starting.remove(name);
      run = waiting.remove(name);
      failures.remove(name);
    }
    if (run != null) for (Runnable r : run) r.run();
  }

  synchronized void addDeathListener(java.util.function.Consumer<String> listener) {
    deathListeners.add(listener);
  }

  /** appDiedLocked: the process is forgotten, its components' records are told. */
  private void died(int pid) {
    String name;
    boolean wasAttached;
    boolean relaunch = false;
    List<java.util.function.Consumer<String>> listeners;
    synchronized (this) {
      name = names.remove(pid);
      if (name == null) return;
      wasAttached = threads.remove(name) != null;
      if (!wasAttached && starting.contains(name)) {
        // Died while starting (before attachApplication), as GmsCore does when it restarts
        // itself: the work waiting for it would wait forever; the process is started again.
        List<Runnable> pending = waiting.get(name);
        relaunch = pending != null && !pending.isEmpty();
        if (!relaunch) starting.remove(name);
      }
      listeners = new ArrayList<>(deathListeners);
    }
    System.err.println("I/ActivityManager: Process " + name + " (pid " + pid + ") has died"
        + (wasAttached ? "" : " before attaching"));
    if (relaunch) launch(name);
    if (wasAttached) for (java.util.function.Consumer<String> l : listeners) l.accept(name);
  }
}
