package aa.host;

import android.content.Context;
import android.hardware.Sensor;
import android.hardware.SensorEvent;
import android.hardware.SensorEventListener2;
import android.hardware.SensorManager;
import android.os.Handler;
import android.os.HandlerThread;
import android.os.SystemClock;
import java.util.ArrayList;
import java.util.List;

/**
 * SensorManager in an application (e2e process-sensors*): the sensors and the features of the device, their events, a
 * light that changes, a flush, the 200 Hz of an application without HIGH_SAMPLING_RATE_SENSORS, and nothing while it is
 * behind the home screen.
 */
public final class SensorsProbe {
  private SensorsProbe() {}

  public static Object run(Object app) {
    new Thread(() -> {
      try {
        check((Context) app);
      } catch (Throwable t) {
        say("échec " + t);
        t.printStackTrace();
      }
      ProcessLauncher.endFromProbe();
    }, "sonde").start();
    return Boolean.FALSE;
  }

  private static void say(String line) {
    System.out.println("capteurs : " + line);
  }

  /** What a listener is told, on a thread of its own. */
  private static final class Listener implements SensorEventListener2 {
    final List<float[]> values = new ArrayList<>();
    final List<Long> times = new ArrayList<>();
    final StringBuilder accuracies = new StringBuilder();
    int flushes;

    @Override
    public synchronized void onSensorChanged(SensorEvent event) {
      values.add(event.values.clone());
      times.add(event.timestamp);
      notifyAll();
    }

    @Override
    public synchronized void onAccuracyChanged(Sensor sensor, int accuracy) {
      accuracies.append(accuracies.length() == 0 ? "" : ", ").append(accuracy);
    }

    @Override
    public synchronized void onFlushCompleted(Sensor sensor) {
      flushes++;
      notifyAll();
    }

    synchronized void clear() {
      values.clear();
      times.clear();
    }

    /** Whether `count` events came, 20 seconds at most. */
    synchronized boolean await(int count) throws InterruptedException {
      long end = SystemClock.elapsedRealtime() + 20000;
      while (values.size() < count) {
        long left = end - SystemClock.elapsedRealtime();
        if (left <= 0) return false;
        wait(left);
      }
      return true;
    }

    synchronized boolean awaitFlush() throws InterruptedException {
      long end = SystemClock.elapsedRealtime() + 20000;
      while (flushes == 0) {
        long left = end - SystemClock.elapsedRealtime();
        if (left <= 0) return false;
        wait(left);
      }
      return true;
    }

    /** The mean time between them, in microseconds, of the first `count` events. */
    synchronized long pace(int count) {
      return (times.get(count - 1) - times.get(0)) / 1000 / (count - 1);
    }

    synchronized boolean ordered() {
      for (int i = 1; i < times.size(); i++) {
        if (times.get(i) <= times.get(i - 1)) return false;
      }
      return true;
    }

    /** Whether nothing came for so long. */
    boolean silent(long ms) throws InterruptedException {
      clear();
      Thread.sleep(ms);
      synchronized (this) {
        return values.isEmpty();
      }
    }
  }

  private static String text(float[] values) {
    return java.util.Arrays.toString(values);
  }

  /** Real ones, whose values nobody knows beforehand (tools/dev/try-sensors.sh). */
  private static void read(SensorManager manager, List<Sensor> all, Handler handler) throws Exception {
    for (Sensor s : all) {
      Listener one = new Listener();
      manager.registerListener(one, s, 20000, handler);
      for (int second = 1; second <= 5; second++) {
        Thread.sleep(1000);
        synchronized (one) {
          say(s.getStringType() + ", " + second + " s : " + one.values.size() + " mesures"
              + (one.values.isEmpty() ? "" : ", " + text(one.values.get(one.values.size() - 1)) + ", précision " + one.accuracies));
        }
      }
      manager.unregisterListener(one);
    }
  }

  private static void check(Context context) throws Exception {
    SensorManager manager = (SensorManager) Reflect.call(context, "getSystemService", "sensor");
    Object packages = Reflect.call(context, "getPackageManager");
    List<Sensor> all = manager.getSensorList(-1);
    say("liste : " + all.size());
    for (Sensor s : all) {
      say(s.getType() + " " + s.getStringType() + ", « " + s.getName() + " », de " + s.getMinDelay() + " à " + s.getMaxDelay()
          + " µs, mode " + s.getReportingMode() + ", portée " + s.getMaximumRange() + (s.isWakeUpSensor() ? ", réveille" : ""));
    }
    StringBuilder features = new StringBuilder();
    for (String f : new String[] {"accelerometer", "compass", "gyroscope", "light", "proximity"}) {
      if ((Boolean) Reflect.call(packages, "hasSystemFeature", "android.hardware.sensor." + f)) features.append(' ').append(f);
    }
    say("fonctions :" + (features.length() == 0 ? " aucune" : features));
    Sensor accelerometer = manager.getDefaultSensor(1), light = manager.getDefaultSensor(5);
    say("par défaut : gyroscope " + manager.getDefaultSensor(4) + ", mouvement " + manager.getDefaultSensor(17));
    if (accelerometer == null || light == null) {
      Listener nobody = new Listener();
      say("sans l'un des deux : écoute " + manager.registerListener(nobody, null, 0, null));
    }
    HandlerThread thread = new HandlerThread("capteurs");
    thread.start();
    Handler handler = new Handler(thread.getLooper());
    if (all.isEmpty() || !all.get(0).getVendor().equals("AA_HOST_SENSORS")) {
      read(manager, all, handler);
      return;
    }
    Listener moves = new Listener();
    say("accéléromètre : écoute " + manager.registerListener(moves, accelerometer, 0, handler) + ", " + moves.await(100));
    synchronized (moves) {
      say("  " + text(moves.values.get(0)) + ", précision " + moves.accuracies + ", dans l'ordre " + moves.ordered());
    }
    // The timestamps are those of the reading, whatever the time the events take to come.
    long fastest = moves.pace(100);
    for (int i = 0; i < 20 && fastest >= 4000; i++) {
      moves.clear();
      moves.await(20);
      fastest = Math.min(fastest, moves.pace(20));
    }
    say("  au plus vite : " + (fastest >= 4800 ? "200 Hz au plus" : fastest < 4000 && fastest >= 2300 ? "plus de 250 Hz" : fastest + " µs"));

    Listener changes = new Listener();
    say("lumière : écoute " + manager.registerListener(changes, light, 3, handler) + ", " + changes.await(2));
    synchronized (changes) {
      say("  " + text(changes.values.get(0)) + " puis " + text(changes.values.get(1)));
    }
    say("  puis rien " + changes.silent(500));
    say("  vidage " + manager.flush(changes) + ", fini " + changes.awaitFlush());

    // Both listen while the application leaves the screen.
    ProbeTask.toBack();
    long end = SystemClock.elapsedRealtime() + 10000;
    while (!moves.silent(200) && SystemClock.elapsedRealtime() < end) {}
    changes.clear();
    say("derrière l'écran d'accueil : silence " + moves.silent(1000) + ", vidage " + manager.flush(changes));
    moves.clear();
    ProbeTask.toFront(context);
    say("revenue : " + moves.await(10) + ", la lumière redite " + changes.await(1) + " " + text(changes.values.get(0)));

    manager.unregisterListener(moves);
    manager.unregisterListener(changes);
    Thread.sleep(100);
    say("plus d'écoute : silence " + moves.silent(300));
    thread.quitSafely();
  }
}
