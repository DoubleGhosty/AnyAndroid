package aa.host;

import java.util.ArrayList;
import java.util.List;

/**
 * Test support: the texts of the views of a process's activities (TextView.getText, in tree
 * order), for a probe of another process (ADR-012 M2c: an activity runs in the process of its
 * android:process, the probe in the first one). Every application process publishes itself as
 * "aa.texts:<process name>" in the service manager; reading only, on its main thread.
 */
public final class ViewTexts extends android.os.Binder {
  private static final int TEXTS = 1;
  private static final String PREFIX = "aa.texts:";

  private ViewTexts() {}

  /** Publishes this process (once its Application exists). */
  static void publish(String processName) {
    try {
      android.os.ServiceManager.addService(PREFIX + processName, new ViewTexts());
    } catch (RuntimeException e) {
      System.err.println("W/AnyAndroid: textes des vues de " + processName + " non publiés : " + e);
    }
  }

  /** The texts of this process's activities whose class name ends with `suffix`. */
  static List<String> local(String suffix) throws Exception {
    List<String> out = new ArrayList<>();
    Object thread = Reflect.callStatic(Reflect.type("android.app.ActivityThread"), "currentActivityThread");
    java.util.Map<?, ?> records = (java.util.Map<?, ?>) Reflect.get(thread, "mActivities");
    for (Object record : records.values()) {
      Object activity = Reflect.get(record, "activity");
      if (activity == null || !activity.getClass().getName().endsWith(suffix)) continue;
      Object decor = Reflect.call(Reflect.call(activity, "getWindow"), "getDecorView");
      collect(decor, out);
    }
    return out;
  }

  /** The same, asked of the process `processName` (empty when it has not published itself). */
  static List<String> remote(String processName, String suffix) throws Exception {
    List<String> out = new ArrayList<>();
    android.os.IBinder b = android.os.ServiceManager.getService(PREFIX + processName);
    if (b == null) return out;
    android.os.Parcel data = android.os.Parcel.obtain();
    android.os.Parcel reply = android.os.Parcel.obtain();
    try {
      data.writeString(suffix);
      b.transact(TEXTS, data, reply, 0);
      reply.setDataPosition(0);
      int n = reply.readInt();
      for (int i = 0; i < n; i++) out.add(reply.readString());
    } finally {
      data.recycle();
      reply.recycle();
    }
    return out;
  }

  @Override
  protected boolean onTransact(int code, android.os.Parcel data, android.os.Parcel reply, int flags) {
    if (code != TEXTS) return false;
    String suffix = data.readString();
    // The views belong to the main thread: read there.
    List<String> texts = new ArrayList<>();
    java.util.concurrent.CountDownLatch done = new java.util.concurrent.CountDownLatch(1);
    new android.os.Handler(android.os.Looper.getMainLooper()).post(() -> {
      try {
        texts.addAll(local(suffix));
      } catch (Exception e) {
        System.err.println("W/AnyAndroid: textes des vues : " + e);
      }
      done.countDown();
    });
    try {
      done.await(5, java.util.concurrent.TimeUnit.SECONDS);
    } catch (InterruptedException e) {
      Thread.currentThread().interrupt();
    }
    synchronized (texts) {
      reply.writeInt(texts.size());
      for (String t : texts) reply.writeString(t);
    }
    return true;
  }

  private static void collect(Object view, List<String> out) throws Exception {
    Class<?> textView = Reflect.type("android.widget.TextView");
    if (textView.isInstance(view)) {
      Object text = Reflect.call(view, "getText");
      if (text != null) {
        for (String line : text.toString().split("\n")) if (!line.isEmpty()) out.add(line);
      }
    }
    Class<?> group = Reflect.type("android.view.ViewGroup");
    if (group.isInstance(view)) {
      int n = (Integer) Reflect.call(view, "getChildCount");
      for (int i = 0; i < n; i++) collect(Reflect.call(view, "getChildAt", i), out);
    }
  }
}
