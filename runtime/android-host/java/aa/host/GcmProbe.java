package aa.host;

import android.content.Intent;

/**
 * Google's GmsCore and its Cloud Messaging, on the real network (ProcessLauncher --probe, the
 * main Looper left free): the device's checkin asked as a phone's system asks it
 * (android.server.checkin.CHECKIN_NOW, which GmsCore's CheckinServiceImposeReceiver receives), the
 * android_id it obtains (kept in GSF's Gservices, content://com.google.android.gsf.gservices),
 * then GmsCore's own "FCM Diagnostics" screen (gcm.GcmDiagnostics) once its GCM service has had
 * time to connect: the text of its views ("Server: Connected", the MCS host and port).
 */
public final class GcmProbe {
  private GcmProbe() {}

  /** At most this long for the checkin, then this long for GCM's connection. */
  static final int CHECKIN_SECONDS = 180, CONNECT_SECONDS = 60;

  public static Object run(Object app) {
    Thread t = new Thread(() -> {
      try {
        probe(app);
      } catch (Throwable e) {
        while (e instanceof java.lang.reflect.InvocationTargetException && e.getCause() != null) e = e.getCause();
        System.out.println("gcm : échec " + e);
      }
      ProcessLauncher.endFromProbe();
    }, "GcmProbe");
    t.start();
    return Boolean.FALSE;
  }

  private static void probe(Object app) throws Exception {
    Intent now = new Intent("android.server.checkin.CHECKIN_NOW");
    now.setPackage("com.google.android.gms");
    app.getClass().getMethod("sendBroadcast", Intent.class).invoke(app, now);
    System.out.println("gcm : checkin demandé");
    long end = System.currentTimeMillis() + CHECKIN_SECONDS * 1000L;
    String id = null;
    while (System.currentTimeMillis() < end) {
      id = gservices(app, "android_id");
      if (id != null) break;
      Thread.sleep(2000);
    }
    System.out.println("gcm : android_id " + (id == null ? "absent" : "présent (" + id.length() + " chiffres)"));
    if (id == null) return;
    // The diagnostics screen shows the state when it resumes: opened again every 10 s until GCM is
    // connected, for at most CONNECT_SECONDS.
    java.util.List<String> text = new java.util.ArrayList<>();
    long until = System.currentTimeMillis() + CONNECT_SECONDS * 1000L;
    while (System.currentTimeMillis() < until) {
      Intent diag = new Intent();
      diag.setComponent(new android.content.ComponentName("com.google.android.gms", "com.google.android.gms.gcm.GcmDiagnostics"));
      diag.addFlags(0x10000000 | 0x04000000);  // FLAG_ACTIVITY_NEW_TASK | FLAG_ACTIVITY_CLEAR_TOP
      app.getClass().getMethod("startActivity", Intent.class).invoke(app, diag);
      Thread.sleep(10000);
      text = diagnosticsText(app);
      if (text.contains("Server: Connected")) break;
    }
    for (String line : text) System.out.println("gcm : diagnostic " + line);
  }

  /**
   * The texts of the "FCM Diagnostics" activity's views, in order: in its own process, that of
   * its android:process (ADR-012 M2c), or in this one.
   */
  private static java.util.List<String> diagnosticsText(Object app) throws Exception {
    java.util.List<String> out = ProcessDebug.local("gcm.GcmDiagnostics");
    if (!out.isEmpty()) return out;
    Object pm = app.getClass().getMethod("getPackageManager").invoke(app);
    android.content.pm.ActivityInfo info = (android.content.pm.ActivityInfo) pm.getClass()
        .getMethod("getActivityInfo", android.content.ComponentName.class, int.class)
        .invoke(pm, new android.content.ComponentName("com.google.android.gms", "com.google.android.gms.gcm.GcmDiagnostics"), 0);
    return ProcessDebug.remote(info.processName, "gcm.GcmDiagnostics");
  }

  /** A value of GSF's Gservices, as Gservices.getString reads it (null when absent). */
  static String gservices(Object app, String key) throws Exception {
    Object resolver = app.getClass().getMethod("getContentResolver").invoke(app);
    android.net.Uri uri = android.net.Uri.parse("content://com.google.android.gsf.gservices");
    Object cursor = resolver.getClass().getMethod("query", android.net.Uri.class, String[].class, String.class,
        String[].class, String.class).invoke(resolver, uri, null, null, new String[] {key}, null);
    if (cursor == null) return null;
    try {
      boolean first = (Boolean) cursor.getClass().getMethod("moveToFirst").invoke(cursor);
      return first ? (String) cursor.getClass().getMethod("getString", int.class).invoke(cursor, 1) : null;
    } finally {
      cursor.getClass().getMethod("close").invoke(cursor);
    }
  }
}
