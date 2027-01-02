package aa.host.services;

import android.app.slice.SliceSpec;
import android.net.Uri;
import android.os.Binder;
import android.os.IBinder;
import java.util.ArrayList;
import java.util.HashMap;
import java.util.HashSet;
import java.util.List;
import java.util.Map;
import java.util.Set;

/**
 * The "slice" service (SliceManagerService): the pins of slices (by package, with their specs)
 * and the permissions granted to packages on slice URIs, kept as SliceManagerService keeps them.
 * No package holds the default assistant or home role, so hasSliceAccess is false for all; a
 * slice is readable by the system, by the package that provides it, and by a package it was
 * granted to.
 */
public final class SliceService extends android.app.slice.ISliceManager.Stub {
  private static final int GRANTED = 0, DENIED = -1;
  private final PackageService packages;
  private final Map<String, Map<Uri, SliceSpec[]>> pins = new HashMap<>();  // package -> uri -> specs
  private final Map<String, Set<Uri>> grants = new HashMap<>();             // package -> uris

  public SliceService(PackageService packages) {
    this.packages = packages;
    packages.changes.onRemoval(r -> {  // SlicePermissionManager.removePkg
      synchronized (this) {
        pins.remove(r.packageName);
        grants.remove(r.packageName);
      }
    });
  }

  public synchronized void pinSlice(String pkg, Uri uri, SliceSpec[] specs, IBinder token) {
    pins.computeIfAbsent(pkg, k -> new HashMap<>()).put(uri, specs);
  }

  public synchronized void unpinSlice(String pkg, Uri uri, IBinder token) {
    Map<Uri, SliceSpec[]> m = pins.get(pkg);
    if (m != null) m.remove(uri);
  }

  public boolean hasSliceAccess(String pkg) {
    return false;
  }

  public synchronized SliceSpec[] getPinnedSpecs(Uri uri, String pkg) {
    for (Map<Uri, SliceSpec[]> m : pins.values()) {
      SliceSpec[] specs = m.get(uri);
      if (specs != null) return specs;
    }
    return new SliceSpec[0];
  }

  public synchronized Uri[] getPinnedSlices(String pkg) {
    List<Uri> out = new ArrayList<>();
    for (Map<Uri, SliceSpec[]> m : pins.values()) {
      for (Uri u : m.keySet()) {
        if (pkg.equals(packageOf(u))) out.add(u);
      }
    }
    return out.toArray(new Uri[0]);
  }

  private String packageOf(Uri uri) {
    android.content.pm.ProviderInfo p = packages.resolveContentProvider(uri.getAuthority(), 0, 0);
    return p == null ? null : p.packageName;
  }

  public synchronized void grantSlicePermission(String pkg, String toPkg, Uri uri) {
    grants.computeIfAbsent(toPkg, k -> new HashSet<>()).add(uri);
  }

  public synchronized void revokeSlicePermission(String pkg, String toPkg, Uri uri) {
    Set<Uri> s = grants.get(toPkg);
    if (s != null) s.remove(uri);
  }

  public synchronized int checkSlicePermission(Uri uri, String callingPkg, int pid, int uid, String[] autoGrant) {
    if (uid == 0 || uid == 1000) return GRANTED;
    String owner = packageOf(uri);
    if (owner != null && owner.equals(callingPkg)) return GRANTED;
    Set<Uri> s = grants.get(callingPkg);
    return s != null && s.contains(uri) ? GRANTED : DENIED;
  }

  public synchronized void grantPermissionFromUser(Uri uri, String pkg, String callingPkg, boolean allSlices) {
    grants.computeIfAbsent(pkg, k -> new HashSet<>()).add(uri);
  }
}
