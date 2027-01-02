package aa.host.services;

import aa.host.Reflect;
import android.content.ComponentName;
import android.content.Intent;
import android.content.IntentFilter;
import android.content.pm.ActivityInfo;
import android.content.pm.ResolveInfo;
import java.io.File;
import java.util.ArrayList;
import java.util.HashSet;
import java.util.List;
import java.util.Set;

/**
 * The activities the user chose in "Open with", for good ("Always") or last ("Just once"): PreferredActivityHelper,
 * PreferredComponent and ComputerEngine.findPreferredActivityBody of Android 17. They outlive the device's restart, in the
 * tags of Android's package-restrictions.xml.
 *
 * <p>Not done: the persistent ones of a device owner, the setup wizard's, and the backup.
 */
final class PreferredActivities {
  /** IntentFilter.MATCH_CATEGORY_MASK. */
  private static final int MATCH_CATEGORY_MASK = 0x0fff0000;
  /** PackageManager.MATCH_DISABLED_COMPONENTS. */
  private static final long MATCH_DISABLED_COMPONENTS = 0x200;
  /** XmlPullParser.END_DOCUMENT, START_TAG. */
  private static final int XML_END_DOCUMENT = 1, XML_START_TAG = 2;
  private static final File FILE = new File("/data/system/preferred-activities.xml");

  /** PreferredActivity and its PreferredComponent. */
  private static final class Preferred {
    final IntentFilter filter;
    final int match;
    final ComponentName component;
    final boolean always;
    /** The activities it was chosen among, null for a last chosen one. */
    final Set<String> set;

    Preferred(IntentFilter filter, int match, Set<String> set, ComponentName component, boolean always) {
      this.filter = filter;
      this.match = match & MATCH_CATEGORY_MASK;
      this.set = set;
      this.component = component;
      this.always = always;
    }
  }

  private final PackageService packages;
  private final List<Preferred> all = new ArrayList<>();

  PreferredActivities(PackageService packages) {
    this.packages = packages;
    if (FILE.exists()) read();
  }

  /** findPreferredActivityBody: the one of `query` the user chose for this intent, null to ask. */
  synchronized ResolveInfo find(Intent intent, String resolvedType, boolean defaultOnly, List<ResolveInfo> query, boolean always,
      boolean removeMatches, boolean queryMayBeFiltered) {
    boolean changed = false;
    try {
      int match = 0;
      for (ResolveInfo ri : query) match = Math.max(match, ri.match);
      match &= MATCH_CATEGORY_MASK;
      for (Preferred p : matching(intent, resolvedType, defaultOnly)) {
        if (p.match != match || (always && !p.always)) continue;
        ActivityInfo info = packages.getActivityInfo(p.component, MATCH_DISABLED_COMPONENTS, 0);
        if (info == null) {
          // Its package has it no more.
          if (!queryMayBeFiltered) changed |= all.remove(p);
          continue;
        }
        for (ResolveInfo ri : query) {
          if (!ri.activityInfo.packageName.equals(info.packageName) || !ri.activityInfo.name.equals(info.name)) continue;
          if (removeMatches && !queryMayBeFiltered) {
            changed |= all.remove(p);
            break;
          }
          if (always && !names(query).equals(p.set)) {
            if (p.set != null && p.set.containsAll(names(query))) {
              // Some of the others are gone: the choice stands, among those left.
              if (!queryMayBeFiltered) {
                all.remove(p);
                all.add(new Preferred(p.filter, p.match, names(query), p.component, true));
                changed = true;
              }
            } else if (!("android.intent.action.MAIN".equals(intent.getAction()) && intent.hasCategory("android.intent.category.HOME"))) {
              // There is a new one: the user is asked again, the choice becomes the last one.
              if (!queryMayBeFiltered) {
                all.remove(p);
                all.add(new Preferred(p.filter, p.match, null, p.component, false));
                changed = true;
              }
              return null;
            }
          }
          return ri;
        }
      }
      return null;
    } finally {
      if (changed) write();
    }
  }

  /** PreferredIntentResolver.queryIntent: by the priority of their filter. */
  private List<Preferred> matching(Intent intent, String resolvedType, boolean defaultOnly) {
    List<Preferred> out = new ArrayList<>();
    for (Preferred p : all) {
      if (intent.getPackage() != null && !intent.getPackage().equals(p.component.getPackageName())) continue;
      if (defaultOnly && !p.filter.hasCategory("android.intent.category.DEFAULT")) continue;
      if (p.filter.match(intent.getAction(), resolvedType, intent.getScheme(), intent.getData(), intent.getCategories(),
          "PackageManager") >= 0) {
        out.add(p);
      }
    }
    out.sort(java.util.Comparator.comparingInt(p -> -p.filter.getPriority()));
    return out;
  }

  private static Set<String> names(List<ResolveInfo> query) {
    Set<String> out = new HashSet<>();
    for (ResolveInfo ri : query) out.add(new ComponentName(ri.activityInfo.packageName, ri.activityInfo.name).flattenToShortString());
    return out;
  }

  private static Set<String> names(ComponentName[] set) {
    if (set == null) return null;
    Set<String> out = new HashSet<>();
    for (ComponentName c : set) {
      if (c == null) return null;
      out.add(c.flattenToShortString());
    }
    return out;
  }

  /** addPreferredActivity, once the caller's right is checked. */
  synchronized void add(IntentFilter filter, int match, ComponentName[] set, ComponentName activity, boolean always,
      boolean removeExisting) {
    if (filter.countActions() == 0) {
      System.err.println("W/PackageManager: Cannot set a preferred activity with no filter actions");
      return;
    }
    if (removeExisting) all.removeIf(p -> sameFilter(p.filter, filter));
    all.add(new Preferred(filter, match, names(set), activity, always));
    write();
  }

  /** The first part of replacePreferredActivity; false when it is already what the caller wants. */
  synchronized boolean removeToReplace(IntentFilter filter, int match, ComponentName[] set, ComponentName activity) {
    List<Preferred> existing = new ArrayList<>();
    for (Preferred p : all) if (sameFilter(p.filter, filter)) existing.add(p);
    if (existing.size() == 1) {
      Preferred p = existing.get(0);
      if (p.always && p.component.equals(activity) && p.match == (match & MATCH_CATEGORY_MASK) && p.set != null
          && p.set.equals(names(set))) {
        return false;
      }
    }
    all.removeAll(existing);
    return true;
  }

  /** Settings.clearPackagePreferredActivities: those of a package, or all with null; whether there was one. */
  synchronized boolean clear(String packageName) {
    boolean changed = all.removeIf(p -> packageName == null || (p.component.getPackageName().equals(packageName) && p.always));
    if (changed) write();
    return changed;
  }

  /** Settings.removePackageLPw: every one of a package that left, the last chosen ones too; whether there was one. */
  synchronized boolean forget(String packageName) {
    boolean changed = all.removeIf(p -> p.component.getPackageName().equals(packageName));
    if (changed) write();
    return changed;
  }

  /** getPreferredActivities: always 0, as Android's. */
  synchronized int list(List<IntentFilter> filters, List<ComponentName> activities, String packageName,
      java.util.function.Predicate<String> seen) {
    for (Preferred p : all) {
      String owner = p.component.getPackageName();
      if (packageName != null && !(owner.equals(packageName) && p.always)) continue;
      if (!seen.test(owner)) continue;
      if (filters != null) filters.add(p.filter);
      if (activities != null) activities.add(p.component);
    }
    return 0;
  }

  private static boolean sameFilter(IntentFilter a, IntentFilter b) {
    return (Boolean) Reflect.callStatic(IntentFilter.class, "filterEquals", a, b);
  }

  // --- The file (Settings.writePreferredActivitiesLPr, readPreferredActivitiesLPw) ---

  private void write() {
    File next = new File(FILE.getPath() + ".new");
    try (java.io.FileOutputStream out = new java.io.FileOutputStream(next)) {
      Object xml = Reflect.callStatic(Reflect.type("android.util.Xml"), "newSerializer");
      Reflect.call(xml, "setOutput", out, "UTF-8");
      Reflect.call(xml, "startDocument", null, true);
      Reflect.call(xml, "startTag", null, "preferred-activities");
      for (Preferred p : all) {
        Reflect.call(xml, "startTag", null, "item");
        Reflect.call(xml, "attribute", null, "name", p.component.flattenToShortString());
        Reflect.call(xml, "attribute", null, "match", Integer.toHexString(p.match));
        Reflect.call(xml, "attribute", null, "always", String.valueOf(p.always));
        if (p.set != null) {
          Reflect.call(xml, "attribute", null, "set", String.valueOf(p.set.size()));
          for (String name : p.set) {
            Reflect.call(xml, "startTag", null, "set");
            Reflect.call(xml, "attribute", null, "name", name);
            Reflect.call(xml, "endTag", null, "set");
          }
        }
        Reflect.call(xml, "startTag", null, "filter");
        Reflect.call(p.filter, "writeToXml", xml);
        Reflect.call(xml, "endTag", null, "filter");
        Reflect.call(xml, "endTag", null, "item");
      }
      Reflect.call(xml, "endTag", null, "preferred-activities");
      Reflect.call(xml, "endDocument");
    } catch (java.io.IOException e) {
      return;  // no /data/system: the choices stay in memory
    }
    if (!next.renameTo(FILE)) System.err.println("W/PackageManager: [AnyAndroid] " + FILE + " non écrit");
  }

  private void read() {
    try (java.io.InputStreamReader in = new java.io.InputStreamReader(new java.io.FileInputStream(FILE),
        java.nio.charset.StandardCharsets.UTF_8)) {
      org.xmlpull.v1.XmlPullParser xml =
          (org.xmlpull.v1.XmlPullParser) Reflect.callStatic(Reflect.type("android.util.Xml"), "newPullParser");
      xml.setInput(in);
      ComponentName component = null;
      int match = 0;
      boolean always = true;
      Set<String> set = null;
      for (int event; (event = xml.next()) != XML_END_DOCUMENT; ) {
        if (event != XML_START_TAG) continue;
        String name = xml.getAttributeValue(null, "name");
        switch (xml.getName()) {
          case "item":
            component = ComponentName.unflattenFromString(name);
            match = Integer.parseInt(xml.getAttributeValue(null, "match"), 16);
            always = Boolean.parseBoolean(xml.getAttributeValue(null, "always"));
            set = xml.getAttributeValue(null, "set") == null ? null : new HashSet<>();
            break;
          case "set":
            if (set != null) set.add(name);
            break;
          case "filter":
            IntentFilter filter = new IntentFilter();
            Reflect.call(filter, "readFromXml", xml);
            if (component != null) all.add(new Preferred(filter, match, set, component, always));
            break;
          default:
            break;
        }
      }
    } catch (java.io.IOException | org.xmlpull.v1.XmlPullParserException | RuntimeException e) {
      System.err.println("W/PackageManager: [AnyAndroid] " + FILE + " : " + e);
    }
  }
}
