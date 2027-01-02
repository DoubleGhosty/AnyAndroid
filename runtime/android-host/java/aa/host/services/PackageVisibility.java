package aa.host.services;

import aa.host.Reflect;
import android.content.Intent;
import android.content.pm.PackageParser;
import android.net.Uri;
import java.util.ArrayList;
import java.util.Arrays;
import java.util.HashSet;
import java.util.IdentityHashMap;
import java.util.List;
import java.util.Map;
import java.util.Set;
import org.xmlpull.v1.XmlPullParser;

/**
 * Whether a package sees another (AppsFilterBase.shouldFilterApplicationInternal, AppsFilterUtils): one that targets Android 11
 * or more only sees those its manifest names in &lt;queries&gt;, unless it holds QUERY_ALL_PACKAGES, and those an interaction
 * made visible to it (grantImplicitAccess): of these, only who started it for a result and who gave it a Uri. Not done: the
 * installer, the libraries and the permissions of another, instrumentation, and a &lt;queries&gt; value given as a resource.
 */
final class PackageVisibility {
  private static final int R = 30;
  private static final String QUERY_ALL_PACKAGES = "android.permission.QUERY_ALL_PACKAGES";
  private static final String ANDROID = "http://schemas.android.com/apk/res/android";
  /** IntentFilter.WILDCARD, WILDCARD_PATH. */
  private static final String WILDCARD = "*", WILDCARD_PATH = "/*";
  /** XmlPullParser. */
  private static final int END_DOCUMENT = 1, START_TAG = 2, END_TAG = 3;

  /** The &lt;queries&gt; of a manifest, which PackageParser does not read. */
  private static final class Queries {
    final Set<String> packages = new HashSet<>(), authorities = new HashSet<>();
    final List<Intent> intents = new ArrayList<>();
  }

  private final Map<PackageParser.Package, Queries> read = new IdentityHashMap<>();
  /** mImplicitlyQueryable: the uid that sees, then the one seen. */
  private final Map<Integer, Set<Integer>> implicit = new java.util.concurrent.ConcurrentHashMap<>();
  /** Of the package manager: those only the system sends are not a way to see their receivers. */
  private final java.util.function.Predicate<String> isProtected;

  PackageVisibility(java.util.function.Predicate<String> isProtected) {
    this.isProtected = isProtected;
  }

  /** AppsFilterImpl.grantImplicitAccess: until the next start. */
  void grantImplicitAccess(int recipientUid, int visibleUid) {
    if (recipientUid == visibleUid) return;
    implicit.computeIfAbsent(recipientUid, uid -> java.util.concurrent.ConcurrentHashMap.newKeySet()).add(visibleUid);
  }

  /** A package that is another now, or gone. */
  void forget(PackageParser.Package p) {
    synchronized (read) {
      read.remove(p);
    }
  }

  /** A uid without package any more, as the one that sees and as the one seen. */
  void uidGone(int uid) {
    implicit.remove(uid);
    for (Set<Integer> seen : implicit.values()) seen.remove(uid);
  }

  boolean hasImplicitAccess(int uid, int visibleUid) {
    Set<Integer> seen = implicit.get(uid);
    return seen != null && seen.contains(visibleUid);
  }

  boolean sees(PackageParser.Package querying, PackageParser.Package target) {
    if (querying.applicationInfo.targetSdkVersion < R) return true;
    if (querying.requestedPermissions != null && querying.requestedPermissions.contains(QUERY_ALL_PACKAGES)) return true;
    Queries q;
    synchronized (read) {
      q = read.computeIfAbsent(querying, PackageVisibility::read);
    }
    if (q.packages.contains(target.packageName)) return true;
    for (Intent intent : q.intents) {
      if (matches(intent, target.services, false) || matches(intent, target.activities, false) || matches(intent, target.receivers, true)
          || matches(intent, target.providers, false)) {
        return true;
      }
    }
    for (PackageParser.Provider p : target.providers) {
      if (!p.info.exported || p.info.authority == null) continue;
      for (String a : p.info.authority.split(";")) if (q.authorities.contains(a)) return true;
    }
    return false;
  }

  /** matchesAnyComponents: of those anyone may use. */
  private boolean matches(Intent intent, List<? extends PackageParser.Component<?>> components, boolean receivers) {
    if (receivers && intent.getAction() != null && isProtected.test(intent.getAction())) return false;
    for (PackageParser.Component<?> c : components) {
      if (c.intents == null || !(Boolean) Reflect.get(Reflect.get(c, "info"), "exported")) continue;
      for (PackageParser.IntentInfo filter : c.intents) {
        if (filter.match(intent.getAction(), intent.getType(), intent.getScheme(), intent.getData(), intent.getCategories(),
            "AppsFilter", true, null) > 0) {
          return true;
        }
      }
    }
    return false;
  }

  /** ParsingPackageUtils.parseQueries. */
  private static Queries read(PackageParser.Package p) {
    Queries out = new Queries();
    String apk = (String) Reflect.get(p, "baseCodePath");
    Object assets = Reflect.callStatic(Reflect.type("android.content.res.ApkAssets"), "loadFromPath", apk);
    try {
      XmlPullParser parser = (XmlPullParser) Reflect.call(assets, "openXml", "AndroidManifest.xml");
      boolean queries = false;
      for (int event = parser.next(); event != END_DOCUMENT; event = parser.next()) {
        String tag = parser.getName();
        if (parser.getDepth() == 2 && (event == START_TAG || event == END_TAG)) {
          queries = event == START_TAG && "queries".equals(tag);
        } else if (queries && event == START_TAG && parser.getDepth() == 3) {
          if ("package".equals(tag)) {
            out.packages.add(value(parser, "name"));
          } else if ("provider".equals(tag)) {
            String authorities = value(parser, "authorities");
            if (authorities != null) out.authorities.addAll(Arrays.asList(authorities.split(";")));
          } else if ("intent".equals(tag)) {
            out.intents.add(readIntent(parser));
          }
        }
      }
    } catch (org.xmlpull.v1.XmlPullParserException | java.io.IOException e) {
      System.err.println("W/PackageManager: [AnyAndroid] <queries> illisible : " + apk + " : " + e);
    } finally {
      Reflect.call(assets, "close");
    }
    return out;
  }

  private static Intent readIntent(XmlPullParser parser) throws org.xmlpull.v1.XmlPullParserException, java.io.IOException {
    Intent intent = new Intent();
    String scheme = null, host = null, type = null;
    for (int event = parser.next(); event != END_DOCUMENT && (event != END_TAG || parser.getDepth() > 3);
        event = parser.next()) {
      if (event != START_TAG) continue;
      if ("action".equals(parser.getName())) {
        intent.setAction(value(parser, "name"));
      } else if ("category".equals(parser.getName())) {
        intent.addCategory(value(parser, "name"));
      } else if ("data".equals(parser.getName())) {
        if (value(parser, "scheme") != null) scheme = value(parser, "scheme");
        if (value(parser, "host") != null) host = value(parser, "host");
        if (value(parser, "mimeType") != null) type = value(parser, "mimeType");
      }
    }
    Uri data = scheme == null ? null : new Uri.Builder().scheme(scheme).authority(host).path(WILDCARD_PATH).build();
    if (type != null) {
      if (!type.contains("/")) type += "/*";
      if (data == null) data = new Uri.Builder().scheme("content").authority(WILDCARD).path(WILDCARD_PATH).build();
    }
    return intent.setDataAndType(data, type);
  }

  private static String value(XmlPullParser parser, String name) {
    return parser.getAttributeValue(ANDROID, name);
  }
}
