package aa.host.services;

import java.io.BufferedReader;
import java.io.File;
import java.io.FileReader;
import java.io.FileWriter;
import java.io.IOException;
import java.util.List;
import java.util.Map;
import java.util.TreeMap;
import java.util.concurrent.CopyOnWriteArrayList;
import java.util.function.Consumer;

/**
 * The packages installed and uninstalled, told to the services that keep something of each of them (what system_server's have
 * from PackageMonitor and from the package manager itself).
 *
 * <p>The installed applications are the device's, but what the services keep (/data/system…) is there once for each application
 * launched by AnyAndroid: a package uninstalled while another was the one launched is told at the next start, from the list of
 * those the services last knew.
 */
public final class PackageChanges {
  /** A package that left. */
  static final class Removal {
    final String packageName;
    final int uid;
    /** No package has its uid any more. */
    final boolean uidGone;
    /** False when its data stay (DELETE_KEEP_DATA): it may come back to them. */
    final boolean dataRemoved;

    Removal(String packageName, int uid, boolean uidGone, boolean dataRemoved) {
      this.packageName = packageName;
      this.uid = uid;
      this.uidGone = uidGone;
      this.dataRemoved = dataRemoved;
    }
  }

  private static final File KNOWN = new File("/data/system/packages-known.list");

  private final List<Consumer<Removal>> removals = new CopyOnWriteArrayList<>();
  private final List<Consumer<String>> updates = new CopyOnWriteArrayList<>();
  private final List<Runnable> installations = new CopyOnWriteArrayList<>();

  /** Called for each package that leaves, out of the package manager's lock and with the system's identity. */
  void onRemoval(Consumer<Removal> listener) {
    removals.add(listener);
  }

  /** Called with the name of a package that another version has just replaced, in the same way. */
  void onUpdate(Consumer<String> listener) {
    updates.add(listener);
  }

  /** Called when a package was installed, updated or uninstalled: for what is made from all of their manifests. */
  void onAnyChange(Runnable listener) {
    installations.add(listener);
  }

  void installed(PackageService packages) {
    for (Runnable r : installations) tell(r);
    write(packages.installedUids());
  }

  void updated(String packageName) {
    for (Consumer<String> l : updates) tell(() -> l.accept(packageName));
  }

  void removed(PackageService packages, Removal removal) {
    tellRemoved(removal);
    write(packages.installedUids());
  }

  private void tellRemoved(Removal removal) {
    for (Consumer<Removal> l : removals) tell(() -> l.accept(removal));
    for (Runnable r : installations) tell(r);
  }

  /** One that fails does not keep the others from it. */
  private static void tell(Runnable r) {
    try {
      PrintManagerService.asSystem(r);
    } catch (RuntimeException e) {
      System.err.println("W/PackageManager: [AnyAndroid] changement d'un paquet non suivi : " + e);
      e.printStackTrace();
    }
  }

  /** Once every service is there: what changed while this system did not run, then the files an uninstallation had to leave. */
  public static void start(PackageService packages) {
    packages.changes.catchUp(packages);
    packages.deleter.finishLeftovers();
  }

  private void catchUp(PackageService packages) {
    Map<String, Integer> known = read();
    if (known.isEmpty() && !new File(PackageService.INSTALLED_LIST).isFile()) return;
    Map<String, Integer> now = packages.installedUids();
    for (Map.Entry<String, Integer> e : known.entrySet()) {
      if (e.getValue().equals(now.get(e.getKey()))) continue;
      int uid = e.getValue();
      boolean kept = !now.containsKey(e.getKey()) && packages.isKept(e.getKey());
      tellRemoved(new Removal(e.getKey(), uid, !kept && !now.containsValue(uid) && !packages.isKept(uid), !kept));
    }
    if (!known.equals(now)) write(now);
  }

  private static Map<String, Integer> read() {
    Map<String, Integer> out = new TreeMap<>();
    if (!KNOWN.isFile()) return out;
    try (BufferedReader r = new BufferedReader(new FileReader(KNOWN))) {
      for (String line; (line = r.readLine()) != null; ) {
        int tab = line.indexOf('\t');
        if (tab > 0) out.put(line.substring(0, tab), Integer.parseInt(line.substring(tab + 1)));
      }
    } catch (IOException | NumberFormatException e) {
      System.err.println("W/PackageManager: [AnyAndroid] " + KNOWN + " : " + e);
    }
    return out;
  }

  private static synchronized void write(Map<String, Integer> packages) {
    File next = new File(KNOWN.getPath() + ".new");
    try (FileWriter w = new FileWriter(next)) {
      for (Map.Entry<String, Integer> e : packages.entrySet()) w.write(e.getKey() + "\t" + e.getValue() + "\n");
    } catch (IOException e) {
      return;  // no /data/system: nothing outlives the process there either
    }
    if (!next.renameTo(KNOWN)) System.err.println("W/PackageManager: [AnyAndroid] " + KNOWN + " non écrit");
  }
}
