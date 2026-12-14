package aa.host.services;

import android.content.pm.PackageParser;
import java.io.File;
import java.util.ArrayList;
import java.util.Arrays;
import java.util.LinkedHashMap;
import java.util.List;
import java.util.Map;
import org.xmlpull.v1.XmlPullParser;

/**
 * The platform's shared Java libraries (SystemConfig's &lt;library&gt; entries of
 * /system/etc/permissions, such as org.apache.http.legacy), which PackageManagerService gives
 * to an application that names them with &lt;uses-library&gt;: ApplicationInfo.sharedLibraryFiles
 * and sharedLibraryInfos, from which LoadedApk makes the class loaders the application's own
 * loader delegates to. An optional library the image lacks is left out; a required one is
 * reported (PackageManagerService refuses such an installation), the application then runs
 * without it.
 */
final class SharedLibraries {
  /** Directories SystemConfig.readAllPermissions reads, in order (the first declaration wins). */
  private static final String[] DIRECTORIES = {
    "/system/etc/permissions", "/system_ext/etc/permissions", "/product/etc/permissions", "/vendor/etc/permissions"
  };

  /** Name to (jar path, dependencies): what the image declares. */
  private static Map<String, String[]> declared;

  private SharedLibraries() {}

  private static synchronized Map<String, String[]> declared() {
    if (declared != null) return declared;
    declared = new LinkedHashMap<>();
    for (String dir : DIRECTORIES) {
      String[] names = new File(dir).list();
      if (names == null) continue;
      Arrays.sort(names);
      for (String n : names) {
        if (n.endsWith(".xml")) read(new File(dir, n));
      }
    }
    return declared;
  }

  /** The names of the libraries the image declares (getSystemSharedLibraryNames). */
  static String[] names() {
    return declared().keySet().toArray(new String[0]);
  }

  /** SystemConfig.readPermissionsFromXml, its &lt;library name file dependency&gt; elements only. */
  /** XmlPullParser.END_DOCUMENT, START_TAG. */
  private static final int END_DOCUMENT = 1, START_TAG = 2;

  private static void read(File xml) {
    try (java.io.FileReader in = new java.io.FileReader(xml)) {
      XmlPullParser parser = (XmlPullParser) aa.host.Reflect.callStatic(aa.host.Reflect.type("android.util.Xml"), "newPullParser");
      parser.setInput(in);
      for (int t = parser.next(); t != END_DOCUMENT; t = parser.next()) {
        if (t != START_TAG || !"library".equals(parser.getName())) continue;
        String name = parser.getAttributeValue(null, "name");
        String file = parser.getAttributeValue(null, "file");
        String deps = parser.getAttributeValue(null, "dependency");
        if (name == null || file == null || declared.containsKey(name)) continue;
        if (!new File(file).exists()) continue;  // SystemConfig skips a library whose file is absent
        declared.put(name, new String[] {file, deps == null ? "" : deps});
      }
    } catch (Exception e) {
      System.err.println("W/SystemConfig: [AnyAndroid] fichier de permissions illisible : " + xml + " : " + e);
    }
  }

  /** What PackageManagerService completes after parsing: the libraries the package uses. */
  static void attach(PackageParser.Package p) {
    List<String> wanted = new ArrayList<>();
    if (p.usesLibraries != null) {
      for (String n : p.usesLibraries) {
        if (declared().containsKey(n)) wanted.add(n);
        else System.err.println("W/PackageManager: [AnyAndroid] bibliothèque requise absente de l'image : " + n);
      }
    }
    if (p.usesOptionalLibraries != null) {
      for (String n : p.usesOptionalLibraries) if (declared().containsKey(n) && !wanted.contains(n)) wanted.add(n);
    }
    if (wanted.isEmpty()) return;
    List<String> files = new ArrayList<>();
    List<Object> infos = new ArrayList<>();
    for (String n : wanted) {
      files.add(declared().get(n)[0]);
      infos.add(info(n, new ArrayList<>()));
    }
    p.applicationInfo.sharedLibraryFiles = files.toArray(new String[0]);
    p.applicationInfo.sharedLibraryInfos = infos;
  }

  /**
   * The SharedLibraryInfo of a built-in library (SystemConfig.SharedLibraryEntry, TYPE_BUILTIN,
   * VERSION_UNDEFINED), with those it depends on.
   */
  private static Object info(String name, List<String> seen) {
    String[] entry = declared().get(name);
    seen.add(name);
    List<Object> dependencies = null;
    for (String d : entry[1].split(":")) {
      if (d.isEmpty() || seen.contains(d) || !declared().containsKey(d)) continue;
      if (dependencies == null) dependencies = new ArrayList<>();
      dependencies.add(info(d, seen));
    }
    try {
      Class<?> type = Class.forName("android.content.pm.SharedLibraryInfo");
      Class<?> versioned = Class.forName("android.content.pm.VersionedPackage");
      Object declaring = versioned.getConstructor(String.class, long.class).newInstance(name, -1L);
      return type.getConstructor(String.class, String.class, List.class, String.class, long.class, int.class,
              versioned, List.class, List.class, boolean.class)
          .newInstance(entry[0], null, null, name, -1L, 0, declaring, null, dependencies, false);
    } catch (ReflectiveOperationException e) {
      throw new IllegalStateException(e);
    }
  }
}
