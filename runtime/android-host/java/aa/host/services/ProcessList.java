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
 * the next request starts it again.
 */
final class ProcessList {
  private final Map<String, Object> threads = new HashMap<>();
  private final Map<Integer, String> names = new HashMap<>();
  private final Map<String, List<Runnable>> waiting = new HashMap<>();
  private final Map<String, List<Runnable>> failures = new HashMap<>();
  private final Set<String> starting = new HashSet<>();
  private final List<java.util.function.Consumer<String>> deathListeners = new ArrayList<>();

  ProcessList() {
    aa.host.Processes.onDeath = this::died;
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
    boolean launch;
    synchronized (this) {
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
    Thread t = new Thread(() -> {
      try {
        System.err.println("I/ActivityManager: Start proc " + name + " for service");
        aa.host.Processes.start(name, null);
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
    List<java.util.function.Consumer<String>> listeners;
    synchronized (this) {
      name = names.remove(pid);
      if (name == null) return;
      threads.remove(name);
      listeners = new ArrayList<>(deathListeners);
    }
    System.err.println("I/ActivityManager: Process " + name + " (pid " + pid + ") has died");
    for (java.util.function.Consumer<String> l : listeners) l.accept(name);
  }
}
