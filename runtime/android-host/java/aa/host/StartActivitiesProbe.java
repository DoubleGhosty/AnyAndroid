package aa.host;

import android.content.Intent;
import java.util.ArrayList;
import java.util.ConcurrentModificationException;
import java.util.Map;

/**
 * Activity.startActivities and Context.startActivities in two-screens (e2e process-start-activities), as an
 * application opens a page with its history below it: only the last activity is created, the ones under it are created
 * when it finishes. An intent without an activity throws, the ones before it stay.
 */
public final class StartActivitiesProbe {
  private StartActivitiesProbe() {}

  /** Intent. */
  private static final int FLAG_ACTIVITY_NEW_TASK = 0x10000000, FLAG_ACTIVITY_CLEAR_TASK = 0x00008000;

  private static final String PACKAGE = "com.anyandroid.samples.nav";

  private static Intent intent(String activity) {
    return new Intent().setComponent(new android.content.ComponentName(PACKAGE, PACKAGE + "." + activity));
  }

  /** ActivityThread.mActivities: the activities created and not destroyed. */
  private static ArrayList<Object> records() throws Exception {
    Object thread = Reflect.callStatic(Class.forName("android.app.ActivityThread"), "currentActivityThread");
    while (true) {
      try {
        return new ArrayList<>(((Map<?, ?>) Reflect.get(thread, "mActivities")).values());
      } catch (ConcurrentModificationException e) {
        Thread.sleep(5);  // the main thread is creating or destroying one
      }
    }
  }

  /** The activity in front once resumed, another one than `previous`. */
  private static Object waitFor(String name, Object previous) throws Exception {
    for (int i = 0; i < 300; i++) {
      for (Object record : records()) {
        Object a = Reflect.get(record, "activity");
        if (a != null && a != previous && a.getClass().getSimpleName().equals(name)
            && Boolean.TRUE.equals(Reflect.call(a, "isResumed"))) {
          return a;
        }
      }
      Thread.sleep(50);
    }
    throw new IllegalStateException(name + " n'est pas au premier plan");
  }

  /** startActivities of an activity or of the application: the name of the exception it threw, or "aucune". */
  private static String start(Object context, Intent... intents) {
    try {
      Reflect.call(context, "startActivities", (Object) intents);
      return "aucune";
    } catch (RuntimeException e) {
      Throwable t = e;
      while (t.getCause() != null) t = t.getCause();
      return t.getClass().getSimpleName();
    }
  }

  private static void say(String text) {
    System.out.println("plusieurs activités : " + text);
  }

  public static Object run(Object application) {
    new Thread(() -> {
      try {
        Object main = waitFor("MainActivity", null);
        String error = start(main, intent("DetailActivity"), intent("MainActivity"));
        Object top = waitFor("MainActivity", main);
        say("la dernière devant, exception " + error + ", créées " + records().size() + ", même tâche "
            + Reflect.call(top, "getTaskId").equals(Reflect.call(main, "getTaskId")));
        Reflect.call(top, "finish");
        Object detail = waitFor("DetailActivity", null);
        say("puis celle d'en dessous");
        error = start(detail, intent("MainActivity"), intent("Absente"));
        Object kept = waitFor("MainActivity", main);
        say("la seconde absente, exception " + error + ", la première reste");
        // From a context without an activity: the application's task, emptied by the first intent.
        error = start(application, intent("MainActivity").addFlags(FLAG_ACTIVITY_NEW_TASK | FLAG_ACTIVITY_CLEAR_TASK),
            intent("DetailActivity"));
        Object last = waitFor("DetailActivity", detail);
        for (int i = 0; records().size() > 1 && i < 200; i++) Thread.sleep(50);  // the others are being destroyed
        say("tâche vidée, exception " + error + ", créées " + records().size());
        Reflect.call(last, "finish");
        waitFor("MainActivity", kept);
        say("puis la nouvelle racine");
      } catch (Throwable t) {
        t.printStackTrace(System.out);
      }
      ProcessLauncher.endFromProbe();
    }, "probe").start();
    return Boolean.FALSE;
  }
}
