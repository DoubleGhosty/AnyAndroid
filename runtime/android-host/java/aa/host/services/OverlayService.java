package aa.host.services;

import java.util.ArrayList;
import java.util.HashMap;
import java.util.List;
import java.util.Map;

/**
 * The "overlay" service (OverlayManagerService), read-only: the runtime resource overlays of the
 * image (/system/overlay and those of product, system_ext and vendor), found by their
 * &lt;overlay&gt; element (framework_packages.cpp). AnyAndroid applies no overlay to resources
 * (AssetManager loads APKs without idmaps), so every overlay is reported as it is: disabled
 * (STATE_DISABLED), mutable unless static. Enabling one needs CHANGE_OVERLAY_PACKAGES, which only
 * the system holds.
 */
public final class OverlayService extends android.content.om.IOverlayManager.Stub {
  /** OverlayInfo.STATE_DISABLED. */
  private static final int STATE_DISABLED = 2;

  private static native String[] nativeOverlays();

  private String[][] overlays;

  private synchronized String[][] overlays() {
    if (overlays == null) {
      String[] lines = nativeOverlays();
      overlays = new String[lines.length][];
      for (int i = 0; i < lines.length; i++) overlays[i] = lines[i].split("\\t", -1);
    }
    return overlays;
  }

  /** OverlayInfo(packageName, overlayName, target, targetOverlayable, category, baseCodePath, state, userId, priority, isMutable, isFabricated). */
  private static android.content.om.OverlayInfo info(String[] o, int userId) {
    try {
      Class<?> type = aa.host.Reflect.type("android.content.om.OverlayInfo");
      return (android.content.om.OverlayInfo) type.getConstructor(String.class, String.class, String.class, String.class,
          String.class, String.class, int.class, int.class, int.class, boolean.class, boolean.class)
          .newInstance(o[0], null, o[2], o[3].isEmpty() ? null : o[3], o[6].isEmpty() ? null : o[6], o[1],
              STATE_DISABLED, userId, Integer.parseInt(o[5]), !Boolean.parseBoolean(o[4]), false);
    } catch (ReflectiveOperationException e) {
      throw new IllegalStateException(e);
    }
  }

  /** getOverlayInfosForTarget: the overlays of that target package. */
  public List getOverlayInfosForTarget(String targetPackageName, int userId) {
    List<android.content.om.OverlayInfo> out = new ArrayList<>();
    if (targetPackageName == null) return out;
    for (String[] o : overlays()) {
      if (targetPackageName.equals(o[2])) out.add(info(o, userId));
    }
    return out;
  }

  /** getOverlayInfo: the overlay package's, or null. */
  public android.content.om.OverlayInfo getOverlayInfo(String packageName, int userId) {
    for (String[] o : overlays()) {
      if (o[0].equals(packageName)) return info(o, userId);
    }
    return null;
  }

  /** getAllOverlays: by target package. */
  public Map getAllOverlays(int userId) {
    Map<String, List<android.content.om.OverlayInfo>> out = new HashMap<>();
    for (String[] o : overlays()) out.computeIfAbsent(o[2], k -> new ArrayList<>()).add(info(o, userId));
    return out;
  }
}
