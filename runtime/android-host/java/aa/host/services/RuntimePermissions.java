package aa.host.services;

import java.io.File;
import java.io.FileOutputStream;
import java.io.IOException;
import java.io.OutputStreamWriter;
import java.io.Writer;
import java.nio.charset.StandardCharsets;
import java.nio.file.Files;
import java.util.Map;
import java.util.TreeMap;
import java.util.regex.Matcher;
import java.util.regex.Pattern;

/**
 * The runtime permission state of user 0 (UidPermissionState of PermissionService, android-17.0.0_r1):
 * per package, whether each runtime permission is granted and its flags
 * (PackageManager.FLAG_PERMISSION_*). Kept, as RuntimePermissionsPersistenceImpl keeps it, in
 * the permission module's device-protected data directory
 * (/data/misc_de/0/apexdata/com.android.permission/runtime-permissions.xml), in its format
 * (runtime-permissions / package / permission name, granted, flags), written after each change.
 * A permission without an entry is denied with no flag, as for a newly installed package
 * targeting API 23 or later.
 */
final class RuntimePermissions {
  static final String PATH = "/data/misc_de/0/apexdata/com.android.permission/runtime-permissions.xml";
  private static final Pattern PACKAGE = Pattern.compile("<package name=\"([^\"]*)\">(.*?)</package>", Pattern.DOTALL);
  private static final Pattern PERMISSION =
      Pattern.compile("<permission name=\"([^\"]*)\" granted=\"(true|false)\" flags=\"([0-9a-fA-F]+)\"");

  /** One permission of a package: granted, and its flags. */
  private static final class State {
    boolean granted;
    int flags;
  }

  private final File file;
  private Map<String, Map<String, State>> packages;

  RuntimePermissions() {
    this(new File(PATH));
  }

  RuntimePermissions(File file) {
    this.file = file;
  }

  synchronized boolean isGranted(String packageName, String permission) {
    State s = state(packageName, permission, false);
    return s != null && s.granted;
  }

  synchronized int flags(String packageName, String permission) {
    State s = state(packageName, permission, false);
    return s == null ? 0 : s.flags;
  }

  /** The flags of a permission without a state yet (not written until a change). */
  synchronized void initialFlags(String packageName, String permission, int flags) {
    if (state(packageName, permission, false) == null) state(packageName, permission, true).flags = flags;
  }

  /** Sets the grant; returns whether it changed. */
  synchronized boolean setGranted(String packageName, String permission, boolean granted) {
    State s = state(packageName, permission, true);
    if (s.granted == granted) return false;
    s.granted = granted;
    write();
    return true;
  }

  /** UidPermissionState.updatePermissionFlags: the bits of mask set to those of values. */
  synchronized boolean updateFlags(String packageName, String permission, int mask, int values) {
    State s = state(packageName, permission, true);
    int updated = (s.flags & ~mask) | (values & mask);
    if (updated == s.flags) return false;
    s.flags = updated;
    write();
    return true;
  }

  /** Those of a package that left with its data. */
  synchronized void forget(String packageName) {
    if (load().remove(packageName) != null) write();
  }

  private State state(String packageName, String permission, boolean create) {
    Map<String, State> forPackage = load().get(packageName);
    if (forPackage == null) {
      if (!create) return null;
      forPackage = new TreeMap<>();
      packages.put(packageName, forPackage);
    }
    State s = forPackage.get(permission);
    if (s == null && create) {
      s = new State();
      forPackage.put(permission, s);
    }
    return s;
  }

  private Map<String, Map<String, State>> load() {
    if (packages != null) return packages;
    packages = new TreeMap<>();
    if (!file.isFile()) return packages;
    String xml;
    try {
      xml = new String(Files.readAllBytes(file.toPath()), StandardCharsets.UTF_8);
    } catch (IOException e) {
      System.err.println("W/PermissionManager: [AnyAndroid] état des permissions illisible : " + e);
      return packages;
    }
    Matcher p = PACKAGE.matcher(xml);
    while (p.find()) {
      Map<String, State> forPackage = new TreeMap<>();
      Matcher m = PERMISSION.matcher(p.group(2));
      while (m.find()) {
        State s = new State();
        s.granted = Boolean.parseBoolean(m.group(2));
        s.flags = (int) Long.parseLong(m.group(3), 16);
        forPackage.put(unescape(m.group(1)), s);
      }
      packages.put(unescape(p.group(1)), forPackage);
    }
    return packages;
  }

  /** RuntimePermissionsPersistenceImpl.writeForUser, synchronously (no 200 ms delay). */
  private void write() {
    StringBuilder out = new StringBuilder("<?xml version='1.0' encoding='UTF-8' standalone='yes' ?>\n");
    out.append("<runtime-permissions>\n");
    for (Map.Entry<String, Map<String, State>> p : packages.entrySet()) {
      out.append("  <package name=\"").append(escape(p.getKey())).append("\">\n");
      for (Map.Entry<String, State> e : p.getValue().entrySet()) {
        out.append("    <permission name=\"").append(escape(e.getKey())).append("\" granted=\"")
            .append(e.getValue().granted).append("\" flags=\"").append(Integer.toHexString(e.getValue().flags))
            .append("\" />\n");
      }
      out.append("  </package>\n");
    }
    out.append("</runtime-permissions>\n");
    File dir = file.getParentFile();
    if (dir != null && !dir.isDirectory() && !dir.mkdirs()) {
      System.err.println("W/PermissionManager: [AnyAndroid] dossier de l'état des permissions non créé : " + dir);
      return;
    }
    // AtomicFile: written beside, then renamed over the old state.
    File temp = new File(file.getPath() + ".new");
    try (Writer w = new OutputStreamWriter(new FileOutputStream(temp), StandardCharsets.UTF_8)) {
      w.write(out.toString());
    } catch (IOException e) {
      System.err.println("W/PermissionManager: [AnyAndroid] état des permissions non écrit : " + e);
      return;
    }
    if (!temp.renameTo(file)) {
      System.err.println("W/PermissionManager: [AnyAndroid] état des permissions non remplacé : " + file);
    }
  }

  private static String escape(String s) {
    return s.replace("&", "&amp;").replace("\"", "&quot;").replace("<", "&lt;").replace(">", "&gt;");
  }

  private static String unescape(String s) {
    return s.replace("&quot;", "\"").replace("&lt;", "<").replace("&gt;", ">").replace("&amp;", "&");
  }
}
