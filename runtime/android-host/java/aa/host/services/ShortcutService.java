package aa.host.services;

import android.content.pm.IShortcutService;
import android.content.pm.ParceledListSlice;
import android.content.pm.ShortcutInfo;
import java.util.ArrayList;
import java.util.LinkedHashMap;
import java.util.List;
import java.util.Map;

/**
 * The "shortcut" service (ShortcutService), reduced: the dynamic shortcuts of each package, kept
 * for the run (ShortcutService saves them in shortcuts.xml), with its quotas (15 per activity,
 * 10 updates per 24 h interval, never consumed here since the application is in the foreground,
 * as ShortcutService does not count updates of a foreground application). There is no launcher:
 * pinning is not supported and no shortcut is pinned or cached. Manifest shortcuts
 * (android.app.shortcuts meta-data, ShortcutParser) are not parsed: the list is empty.
 */
public final class ShortcutService extends IShortcutService.Stub {
  /** ShortcutManager.FLAG_MATCH_DYNAMIC. */
  private static final int FLAG_MATCH_DYNAMIC = 1 << 1;
  /** ShortcutService.DEFAULT_MAX_SHORTCUTS_PER_ACTIVITY, DEFAULT_MAX_UPDATES_PER_INTERVAL. */
  private static final int MAX_SHORTCUTS_PER_ACTIVITY = 15, MAX_UPDATES_PER_INTERVAL = 10;
  /** ShortcutService.DEFAULT_RESET_INTERVAL_SEC. */
  private static final long RESET_INTERVAL_MS = 24 * 3600 * 1000L;
  /** DEFAULT_MAX_ICON_DIMENSION_DP at the display's density (420 dpi). */
  private static final int MAX_ICON_DIMENSION_PX = 96 * 420 / 160;

  /** Dynamic shortcuts by package, then id, in the order they were set. */
  private final Map<String, Map<String, ShortcutInfo>> dynamic = new LinkedHashMap<>();

  public ShortcutService(PackageService packages) {
    packages.changes.onRemoval(r -> {  // cleanUpPackageLocked
      synchronized (this) {
        dynamic.remove(r.packageName);
      }
    });
  }

  private Map<String, ShortcutInfo> of(String packageName) {
    return dynamic.computeIfAbsent(packageName, k -> new LinkedHashMap<>());
  }

  @SuppressWarnings("unchecked")
  private static List<ShortcutInfo> list(ParceledListSlice slice) {
    return slice == null ? new ArrayList<>() : (List<ShortcutInfo>) slice.getList();
  }

  public synchronized ParceledListSlice getShortcuts(String packageName, int matchFlags, int userId) {
    List<ShortcutInfo> out = new ArrayList<>();
    if ((matchFlags & FLAG_MATCH_DYNAMIC) != 0) out.addAll(of(packageName).values());
    return new ParceledListSlice<>(out);
  }

  public synchronized boolean setDynamicShortcuts(String packageName, ParceledListSlice shortcuts, int userId) {
    Map<String, ShortcutInfo> m = of(packageName);
    m.clear();
    for (ShortcutInfo s : list(shortcuts)) m.put(s.getId(), s);
    return true;
  }

  public synchronized boolean addDynamicShortcuts(String packageName, ParceledListSlice shortcuts, int userId) {
    for (ShortcutInfo s : list(shortcuts)) of(packageName).put(s.getId(), s);
    return true;
  }

  public synchronized void pushDynamicShortcut(String packageName, ShortcutInfo shortcut, int userId) {
    of(packageName).put(shortcut.getId(), shortcut);
  }

  /** updateShortcuts: the dynamic ones of those ids are replaced; others are ignored. */
  public synchronized boolean updateShortcuts(String packageName, ParceledListSlice shortcuts, int userId) {
    Map<String, ShortcutInfo> m = of(packageName);
    for (ShortcutInfo s : list(shortcuts)) if (m.containsKey(s.getId())) m.put(s.getId(), s);
    return true;
  }

  public synchronized void removeDynamicShortcuts(String packageName, List shortcutIds, int userId) {
    if (shortcutIds != null) for (Object id : shortcutIds) of(packageName).remove(id);
  }

  public synchronized void removeAllDynamicShortcuts(String packageName, int userId) {
    of(packageName).clear();
  }

  public void removeLongLivedShortcuts(String packageName, List shortcutIds, int userId) {
    removeDynamicShortcuts(packageName, shortcutIds, userId);
  }

  public void enableShortcuts(String packageName, List shortcutIds, int userId) {}

  public void disableShortcuts(String packageName, List shortcutIds, CharSequence disabledMessage,
      int disabledMessageResId, int userId) {
    removeDynamicShortcuts(packageName, shortcutIds, userId);
  }

  public int getMaxShortcutCountPerActivity(String packageName, int userId) {
    return MAX_SHORTCUTS_PER_ACTIVITY;
  }

  public int getRemainingCallCount(String packageName, int userId) {
    return MAX_UPDATES_PER_INTERVAL;
  }

  public long getRateLimitResetTime(String packageName, int userId) {
    return System.currentTimeMillis() + RESET_INTERVAL_MS;
  }

  public int getIconMaxDimensions(String packageName, int userId) {
    return MAX_ICON_DIMENSION_PX;
  }

  public void reportShortcutUsed(String packageName, String shortcutId, int userId) {}

  public void onApplicationActive(String packageName, int userId) {}

  /** No launcher: pinning is not supported. */
  public boolean isRequestPinItemSupported(String callingPackageName, int requestType, int userId) {
    return false;
  }

  public boolean requestPinShortcut(String packageName, ShortcutInfo shortcut, android.content.IntentSender resultIntent,
      int userId) {
    return false;
  }

  public ParceledListSlice getShareTargets(String packageName, android.content.IntentFilter filter, int userId) {
    return new ParceledListSlice<>(new ArrayList<>());
  }

  public boolean hasShareTargets(String packageName, String packageToCheck, int userId) {
    return false;
  }
}
