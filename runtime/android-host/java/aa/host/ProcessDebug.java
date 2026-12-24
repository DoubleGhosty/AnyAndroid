package aa.host;

import java.util.ArrayList;
import java.util.List;

/**
 * Test support for the processes of an application (ADR-012), published by each as
 * "aa.debug:<process name>" in the service manager and served on its main thread:
 * <ul>
 *   <li>TEXTS: the texts of the views of its activities (TextView.getText, in tree order), for a
 *       probe of another process (an activity runs in the process of its android:process);
 *   <li>PROBE: runs a probe (exec … ProcessLauncher pkg --probe class) there, with that
 *       process's Application, as the first process runs it when the application is its own
 *       (with a system_server of its own, M2e, the application is a child);
 *   <li>DRAWN: returns once the process has drawn its next frame (exec --until-resumed: the
 *       frame of the resumed activity, sent to the compositor before this reply).
 * </ul>
 */
public final class ProcessDebug extends android.os.Binder {
  private static final int TEXTS = 1, PROBE = 2, DRAWN = 3;
  private static final String PREFIX = "aa.debug:";

  private ProcessDebug() {}

  /** Publishes this process (once its Application exists). */
  static void publish(String processName) {
    try {
      android.os.ServiceManager.addService(PREFIX + processName, new ProcessDebug());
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

  /**
   * Runs the probe `className` in the process `processName` (its run(Application) on its main
   * thread); true when it returned Boolean.FALSE (it ends the run itself later, endFromProbe).
   */
  static boolean runProbe(String processName, String className) throws Exception {
    android.os.IBinder b = android.os.ServiceManager.getService(PREFIX + processName);
    if (b == null) throw new IllegalStateException("[AnyAndroid] processus " + processName + " non publié pour la sonde");
    android.os.Parcel data = android.os.Parcel.obtain();
    android.os.Parcel reply = android.os.Parcel.obtain();
    try {
      data.writeString(className);
      b.transact(PROBE, data, reply, 0);
      reply.setDataPosition(0);
      return reply.readInt() != 0;
    } finally {
      data.recycle();
      reply.recycle();
    }
  }

  /** Waits until the process `processName` has drawn its next frame (at most 5 s). */
  static void awaitDrawn(String processName) throws Exception {
    android.os.IBinder b = android.os.ServiceManager.getService(PREFIX + processName);
    if (b == null) return;
    android.os.Parcel data = android.os.Parcel.obtain();
    android.os.Parcel reply = android.os.Parcel.obtain();
    try {
      b.transact(DRAWN, data, reply, 0);
    } finally {
      data.recycle();
      reply.recycle();
    }
  }

  @Override
  protected boolean onTransact(int code, android.os.Parcel data, android.os.Parcel reply, int flags) {
    if (code == DRAWN) {
      // The next frame's callbacks, its traversal (the drawing) among them, then this post.
      java.util.concurrent.CountDownLatch drawn = new java.util.concurrent.CountDownLatch(1);
      android.os.Handler main = new android.os.Handler(android.os.Looper.getMainLooper());
      main.post(() -> android.view.Choreographer.getInstance().postFrameCallback(t -> main.post(drawn::countDown)));
      try {
        drawn.await(5, java.util.concurrent.TimeUnit.SECONDS);
      } catch (InterruptedException e) {
        Thread.currentThread().interrupt();
      }
      return true;
    }
    if (code == PROBE) {
      String className = data.readString();
      boolean[] keep = {false};
      java.util.concurrent.CountDownLatch ran = new java.util.concurrent.CountDownLatch(1);
      new android.os.Handler(android.os.Looper.getMainLooper()).post(() -> {
        try {
          Object app = Reflect.callStatic(Reflect.type("android.app.ActivityThread"), "currentApplication");
          Object result = Class.forName(className).getMethod("run", Object.class).invoke(null, app);
          keep[0] = Boolean.FALSE.equals(result);
          Launcher.ended = !keep[0];
        } catch (ReflectiveOperationException e) {
          Throwable cause = e.getCause() != null ? e.getCause() : e;
          System.out.println("sonde : échec " + cause);
        } finally {
          ran.countDown();
        }
      });
      try {
        ran.await();
      } catch (InterruptedException e) {
        Thread.currentThread().interrupt();
      }
      reply.writeInt(keep[0] ? 1 : 0);
      return true;
    }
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
