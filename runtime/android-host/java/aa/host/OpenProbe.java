package aa.host;

import android.content.ComponentName;
import android.content.Intent;
import android.net.Uri;
import java.io.File;
import java.lang.reflect.Method;
import java.util.Collections;

/**
 * What a click on a picture does when two applications open it (e2e process-open-with): the platform's "Open with"
 * (com.android.internal.app.ResolverActivity). share-demo installs share-target, which opens pictures as the image's
 * Gallery does, then opens the same picture three times. The user (the test's input) chooses share-target for once, then
 * always: the third time nothing is asked. Nor on the next start of the device, until there is a third application to
 * choose from; that one gone, the choice made among the three stands ({@link Again}).
 */
public final class OpenProbe {
  private OpenProbe() {}

  private static int opened;
  private static int times;
  /** Before which opening share-demo shows pictures too; before the next one, it does no longer. */
  private static int newcomer = -1;

  public static Object run(Object app) throws Exception {
    ShareProbe.writePictures(app);
    InstallProbe.install(app, Collections.singletonList(new File("/sdcard/share-target.apk")), null);
    Object pm = Reflect.call(app, "getPackageManager");
    Method packageInfo = pm.getClass().getMethod("getPackageInfo", String.class, int.class);
    for (int i = 0; ; i++) {  // commit() does not wait for the installation
      try {
        packageInfo.invoke(pm, "com.anyandroid.samples.share.target", 0);
        break;
      } catch (java.lang.reflect.InvocationTargetException notYet) {
        if (i == 600) throw notYet;
        Thread.sleep(50);
      }
    }
    start(3);
    return Boolean.FALSE;
  }

  /**
   * The device restarted: the choice stands. Then share-demo enables its own viewer: the user is asked again, and chooses
   * share-target for good. Then it disables it.
   */
  public static final class Again {
    private Again() {}

    public static Object run(Object app) throws Exception {
      ShareProbe.writePictures(app);
      newcomer = 1;
      start(2);
      return Boolean.FALSE;
    }
  }

  private static void start(int count) {
    times = count;
    ShareProbe.step = OpenProbe::next;
    Reflect.call(ShareProbe.sender, "runOnUiThread", (Runnable) OpenProbe::next);
  }

  private static void next() {
    if (newcomer >= 0 && opened >= newcomer) {
      Reflect.call(Reflect.call(ShareProbe.sender, "getPackageManager"), "setComponentEnabledSetting",
          new ComponentName("com.anyandroid.samples.share", "com.anyandroid.samples.share.ViewActivity"),
          opened == newcomer ? 1 : 2 /* COMPONENT_ENABLED_STATE_ENABLED, _DISABLED */, 1 /* DONT_KILL_APP */);
    }
    Intent view = new Intent("android.intent.action.VIEW");
    view.setDataAndType(Uri.parse(ShareProbe.PICTURES + "image.png"), "image/png");
    view.addFlags(1);  // FLAG_GRANT_READ_URI_PERMISSION
    Object pm = Reflect.call(ShareProbe.sender, "getPackageManager");
    Object best = Reflect.call(pm, "resolveActivity", view, 0x00010000 /* MATCH_DEFAULT_ONLY */);
    Object info = best == null ? null : Reflect.get(best, "activityInfo");
    System.out.println("ouvrir : " + (info == null ? null
        : new ComponentName((String) Reflect.get(info, "packageName"), (String) Reflect.get(info, "name")).flattenToShortString()));
    if (opened++ == times) {
      System.out.println("ouvrir : fini");
      ProcessLauncher.endFromProbe();
      return;
    }
    Reflect.call(ShareProbe.sender, "startActivity", view);
  }
}
