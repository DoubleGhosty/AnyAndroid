package aa.host.services;

import aa.host.Reflect;
import java.io.File;
import java.io.IOException;
import java.io.StringReader;
import java.nio.charset.StandardCharsets;
import java.nio.file.Files;
import java.util.ArrayList;
import java.util.Collections;
import java.util.List;
import org.xmlpull.v1.XmlPullParser;
import org.xmlpull.v1.XmlPullParserException;

/**
 * The image's &lt;split-permission&gt; elements (SystemConfig.readSplitPermission,
 * android-17.0.0_r1): an application that requests a permission and targets an API below the
 * element's targetSdk also requests its new permissions (WRITE_EXTERNAL_STORAGE:
 * READ_EXTERNAL_STORAGE, then READ_MEDIA_IMAGES...). PackageParser adds them to the package's
 * requested and implicit permissions, PermissionController grants them with their source.
 */
final class SplitPermissions {
  private static final int END_DOCUMENT = 1, START_TAG = 2, END_TAG = 3;
  /** Build.VERSION_CODES.CUR_DEVELOPMENT + 1: an element without targetSdk applies to every target. */
  private static final int ANY_TARGET = 10001;
  private static final String ANDROID_NS = "http://schemas.android.com/apk/res/android";
  /** The directories of SystemConfig.readAllPermissions that may hold these elements, in its order. */
  private static final String[] DIRS = {
    "/system/etc/sysconfig", "/system/etc/permissions", "/vendor/etc/sysconfig", "/vendor/etc/permissions",
    "/odm/etc/sysconfig", "/odm/etc/permissions", "/product/etc/sysconfig", "/product/etc/permissions",
    "/system_ext/etc/sysconfig", "/system_ext/etc/permissions"
  };

  private static final class Split {
    String source;
    final List<String> added = new ArrayList<>();
    int targetSdk = ANY_TARGET;
    String featureFlag;
    boolean negated;
  }

  private static List<Split> all;

  private SplitPermissions() {}

  /**
   * SystemConfig.getSplitPermissions as SplitPermissionInfoParcelable: without `includeDisabled`,
   * those whose feature flag is off are left out (AconfigFlags.skip).
   */
  static List<Object> parcelables(boolean includeDisabled) {
    List<Object> out = new ArrayList<>();
    for (Split s : read()) {
      if (!includeDisabled && !enabled(s)) continue;
      out.add(Reflect.newInstance(Reflect.type("android.content.pm.permission.SplitPermissionInfoParcelable"),
          s.source, s.added, s.targetSdk, s.featureFlag, s.negated));
    }
    return out;
  }

  /** ExternalState.implicitToSourcePermissions: the permissions that `permission` is split from. */
  static List<String> sources(String permission) {
    List<String> out = new ArrayList<>();
    for (Split s : read()) if (s.added.contains(permission) && enabled(s)) out.add(s.source);
    return out;
  }

  private static boolean enabled(Split s) {
    if (s.featureFlag == null) return true;
    Object flags = Reflect.callStatic(Reflect.type("com.android.internal.pm.pkg.component.AconfigFlags"), "getInstance");
    return !(Boolean) Reflect.call(flags, "skip", null, s.featureFlag, s.negated);
  }

  private static synchronized List<Split> read() {
    if (all != null) return all;
    List<Split> out = new ArrayList<>();
    for (String dir : DIRS) {
      File[] files = new File(dir).listFiles();
      if (files == null) continue;
      java.util.Arrays.sort(files);
      for (File f : files) {
        if (!f.getName().endsWith(".xml")) continue;
        try {
          String xml = new String(Files.readAllBytes(f.toPath()), StandardCharsets.UTF_8);
          if (xml.contains("<split-permission")) parse(xml, f, out);
        } catch (IOException | XmlPullParserException e) {
          System.err.println("W/SystemConfig: Got exception parsing permissions. " + e);
        }
      }
    }
    all = Collections.unmodifiableList(out);
    return all;
  }

  private static void parse(String xml, File file, List<Split> out) throws IOException, XmlPullParserException {
    XmlPullParser parser = (XmlPullParser) Reflect.callStatic(Reflect.type("android.util.Xml"), "newPullParser");
    parser.setInput(new StringReader(xml));
    Split open = null;
    for (int e = parser.next(); e != END_DOCUMENT; e = parser.next()) {
      boolean split = (e == START_TAG || e == END_TAG) && "split-permission".equals(parser.getName());
      if (e == END_TAG && split) {
        if (open != null && open.source != null && !open.added.isEmpty()) out.add(open);
        open = null;
      } else if (e == START_TAG && split) {
        open = new Split();
        String flag = parser.getAttributeValue(ANDROID_NS, "featureFlag");
        if (flag == null) flag = parser.getAttributeValue(null, "featureFlag");
        if (flag != null) {
          flag = flag.trim();
          open.negated = flag.startsWith("!");
          open.featureFlag = open.negated ? flag.substring(1).trim() : flag;
        }
        open.source = parser.getAttributeValue(null, "name");
        if (open.source == null) System.err.println("W/SystemConfig: <split-permission> without name in " + file);
        String target = parser.getAttributeValue(null, "targetSdk");
        if (target != null && !target.isEmpty()) {
          try {
            open.targetSdk = Integer.parseInt(target);
          } catch (NumberFormatException wrong) {
            System.err.println("W/SystemConfig: <split-permission> targetSdk not an integer in " + file);
            open.source = null;
          }
        }
      } else if (e == START_TAG && open != null && "new-permission".equals(parser.getName())) {
        String added = parser.getAttributeValue(null, "name");
        if (added == null || added.isEmpty()) System.err.println("W/SystemConfig: name is required for <new-permission> in " + file);
        else open.added.add(added);
      }
    }
  }
}
