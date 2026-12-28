package aa.host;

import android.content.BroadcastReceiver;
import android.content.Context;
import android.content.Intent;
import android.media.MediaMetadata;
import android.media.session.MediaController;
import android.media.session.MediaSession;
import android.media.session.PlaybackState;
import android.os.Bundle;
import java.lang.reflect.InvocationHandler;
import java.lang.reflect.InvocationTargetException;
import java.lang.reflect.Method;
import java.lang.reflect.Proxy;
import java.util.ArrayList;
import java.util.List;
import java.util.concurrent.LinkedBlockingQueue;
import java.util.concurrent.TimeUnit;

/**
 * A media application and those who control it (e2e process-media-session), run in the process of platform-demo once its
 * activity is in the foreground (ProcessLauncher --probe): MediaSession, MediaController and MediaSessionManager of the
 * real framework over the "media_session" service (MediaSessionService, MediaSessionRecord). A controller reads and is
 * told of the title, the state, whose position moves while it plays, and the queue; its orders reach the callback of
 * the session; the active sessions of the application's own package are listed, everyone's are refused to it; a media
 * key goes to the session whose application plays a sound, then, the session released, to the receiver it had named.
 * One line per check.
 */
public final class MediaSessionProbe {
  private MediaSessionProbe() {}

  private interface Check {
    String run() throws Throwable;
  }

  private static Throwable cause(Throwable t) {
    while (t instanceof InvocationTargetException && t.getCause() != null) t = t.getCause();
    return t;
  }

  private static void check(String what, Check c) {
    String result;
    try {
      result = c.run();
    } catch (Throwable t) {
      Throwable e = cause(t);
      result = "échec : " + e.getClass().getName() + (e.getMessage() == null ? "" : " (" + e.getMessage() + ")");
    }
    System.out.println("média : " + what + " : " + result);
  }

  /** What the callbacks were told, in order. */
  private static final class Told {
    private final LinkedBlockingQueue<String> events = new LinkedBlockingQueue<>();

    void add(String event) {
      events.add(event);
    }

    /** The next event that begins with `prefix`; those before it are left out. */
    String next(String prefix) throws InterruptedException {
      for (String e; (e = events.poll(20, TimeUnit.SECONDS)) != null;) {
        if (e.startsWith(prefix)) return e;
      }
      return "(rien : " + prefix + ")";
    }

    /** The next event, whatever it is. */
    String next() throws InterruptedException {
      return next("");
    }
  }

  private static final class Player extends MediaSession.Callback {
    final Told told;

    Player(Told told) {
      this.told = told;
    }

    @Override
    public void onPlay() {
      told.add("lecture");
    }

    @Override
    public void onPause() {
      told.add("pause");
    }

    @Override
    public void onSeekTo(long pos) {
      told.add("position " + pos);
    }

    @Override
    public void onSkipToQueueItem(long id) {
      told.add("morceau " + id);
    }

    @Override
    public void onCustomAction(String action, Bundle extras) {
      told.add("action " + action + " " + extras.getInt("n"));
    }
  }

  private static final class Watcher extends MediaController.Callback {
    final Told told;

    Watcher(Told told) {
      this.told = told;
    }

    @Override
    public void onMetadataChanged(MediaMetadata metadata) {
      told.add("titre " + title(metadata));
    }

    @Override
    public void onPlaybackStateChanged(PlaybackState state) {
      told.add("état " + state.getState());
    }

    @Override
    public void onQueueChanged(List<MediaSession.QueueItem> queue) {
      told.add("file " + (queue == null ? "vide" : "" + queue.size()));
    }

    @Override
    public void onSessionEvent(String event, Bundle extras) {
      told.add("événement " + event);
    }

    @Override
    public void onSessionDestroyed() {
      told.add("fin");
    }
  }

  private static String title(Object metadata) {
    return metadata == null ? "aucun" : (String) Reflect.call(metadata, "getString", "android.media.metadata.TITLE");
  }

  private static Object listener(String type, InvocationHandler handler) {
    Class<?> c = Reflect.type(type);
    return Proxy.newProxyInstance(MediaSessionProbe.class.getClassLoader(), new Class<?>[] {c}, (proxy, method, args) -> {
      switch (method.getName()) {
        case "hashCode":
          return System.identityHashCode(proxy);
        case "equals":
          return proxy == args[0];
        case "toString":
          return type;
        default:
          return handler.invoke(proxy, method, args);
      }
    });
  }

  /** PlaybackState.Builder: `state` at 30 s, normal speed, ACTION_PLAY, PAUSE, SEEK_TO, PLAY_PAUSE. */
  private static Object state(int state) {
    Object builder = Reflect.newInstance(Reflect.type("android.media.session.PlaybackState$Builder"));
    Reflect.call(builder, "setState", state, 30000L, state == 3 ? 1f : 0f);
    Reflect.call(builder, "setActions", 4L | 2L | 256L | 512L);
    return Reflect.call(builder, "build");
  }

  private static void key(Object manager, int code) {
    Class<?> type = Reflect.type("android.view.KeyEvent");
    long now = (Long) Reflect.callStatic(Reflect.type("android.os.SystemClock"), "uptimeMillis");
    for (int action = 0; action <= 1; action++) {
      Reflect.call(manager, "dispatchMediaKeyEvent", Reflect.newInstance(type, now, now, action, code, 0), false);
    }
  }

  public static Object run(Object app) throws Exception {
    try {
      check(app);
    } catch (Throwable t) {
      System.out.println("média : échec " + cause(t));
    }
    ProcessLauncher.endFromProbe();
    return Boolean.FALSE;
  }

  private static void check(Object app) throws Throwable {
    Context context = (Context) app;
    Object thread = Reflect.newInstance(Reflect.type("android.os.HandlerThread"), "média");
    Reflect.call(thread, "start");
    Object handler = Reflect.newInstance(Reflect.type("android.os.Handler"), Reflect.call(thread, "getLooper"));
    Object manager = Reflect.call(context, "getSystemService", "media_session");
    String packageName = (String) Reflect.call(context, "getPackageName");
    Told player = new Told();
    Told watcher = new Told();
    Told lists = new Told();
    Told keys = new Told();
    java.util.concurrent.Executor direct = Runnable::run;

    Object active = listener("android.media.session.MediaSessionManager$OnActiveSessionsChangedListener", (p, m, a) -> {
      lists.add("" + ((List<?>) a[0]).size());
      return null;
    });
    check("propres sessions", () -> {
      Reflect.call(manager, "addOnActiveSessionsForPackageChangedListener", packageName, direct, active);
      return ((List<?>) Reflect.call(manager, "getActiveSessionsForPackage", packageName)).size() + " active";
    });
    check("celles de tous", () -> {
      try {
        manager.getClass().getMethod("getActiveSessions", Reflect.type("android.content.ComponentName")).invoke(manager, (Object) null);
        return "données";
      } catch (InvocationTargetException e) {
        return "refusées (" + cause(e).getMessage() + ")";
      }
    });

    Object session = Reflect.newInstance(Reflect.type("android.media.session.MediaSession"), context, "sonde");
    Reflect.call(session, "setCallback", new Player(player), handler);
    Object token = Reflect.call(session, "getSessionToken");
    Object controller = Reflect.newInstance(Reflect.type("android.media.session.MediaController"), context, token);
    Reflect.call(controller, "registerCallback", new Watcher(watcher), handler);
    check("session", () -> {
      Reflect.call(session, "setActive", true);
      String told = lists.next("1");
      List<?> all = (List<?>) Reflect.call(manager, "getActiveSessionsForPackage", packageName);
      return "prévenue de " + told + ", « " + Reflect.call(controller, "getTag") + " » de " + Reflect.call(controller, "getPackageName")
          + ", la même " + all.get(0).equals(token);
    });
    check("titre", () -> {
      Object builder = Reflect.newInstance(Reflect.type("android.media.MediaMetadata$Builder"));
      Reflect.call(builder, "putString", "android.media.metadata.TITLE", "Morceau");
      Reflect.call(builder, "putLong", "android.media.metadata.DURATION", 30100L);
      Reflect.call(session, "setMetadata", Reflect.call(builder, "build"));
      return watcher.next() + ", lu " + title(Reflect.call(controller, "getMetadata"));
    });
    check("état", () -> {
      Reflect.call(session, "setPlaybackState", state(3));
      String told = watcher.next();
      Thread.sleep(300);
      // It has moved for 300 ms, but the piece ends at 30.1 s.
      PlaybackState now = (PlaybackState) Reflect.call(controller, "getPlaybackState");
      return told + ", lu " + now.getState() + " à " + now.getPosition();
    });
    check("file", () -> {
      List<Object> queue = new ArrayList<>();
      for (int i = 0; i < 50; i++) {
        Object builder = Reflect.newInstance(Reflect.type("android.media.MediaDescription$Builder"));
        Reflect.call(builder, "setMediaId", "m" + i);
        queue.add(Reflect.newInstance(Reflect.type("android.media.session.MediaSession$QueueItem"), Reflect.call(builder, "build"), (long) i));
      }
      Reflect.call(session, "setQueue", queue);
      String told = watcher.next();
      List<?> read = (List<?>) Reflect.call(controller, "getQueue");
      Object last = Reflect.call(read.get(49), "getDescription");
      Reflect.call(session, "setQueue", (Object) null);
      return told + ", lu " + read.size() + ", dernier " + Reflect.call(last, "getMediaId") + ", puis " + watcher.next();
    });
    check("ordres", () -> {
      Object controls = Reflect.call(controller, "getTransportControls");
      Bundle args = new Bundle();
      args.putInt("n", 7);
      Reflect.call(controls, "play");
      Reflect.call(controls, "seekTo", 1234L);
      Reflect.call(controls, "skipToQueueItem", 12L);
      Reflect.call(controls, "sendCustomAction", "aimer", args);
      Reflect.call(session, "sendSessionEvent", "bonjour", args);
      return player.next() + ", " + player.next() + ", " + player.next() + ", " + player.next() + ", " + watcher.next();
    });
    check("volume", () -> {
      Object info = Reflect.call(controller, "getPlaybackInfo");
      return "type " + Reflect.call(info, "getPlaybackType") + ", " + Reflect.call(info, "getCurrentVolume") + "/"
          + Reflect.call(info, "getMaxVolume");
    });

    String action = packageName + ".TOUCHE";
    Object filter = Reflect.newInstance(Reflect.type("android.content.IntentFilter"), action);
    Reflect.call(context, "registerReceiver", new BroadcastReceiver() {
      @Override
      public void onReceive(Context c, Intent intent) {
        Object event = Reflect.call(intent, "getParcelableExtra", "android.intent.extra.KEY_EVENT");
        keys.add("touche " + Reflect.call(event, "getKeyCode") + " " + Reflect.call(event, "getAction"));
      }
    }, filter, null, handler, 4);  // RECEIVER_NOT_EXPORTED
    check("touches", () -> {
      // FLAG_MUTABLE: the key is an extra of the intent sent.
      Object pending = Reflect.callStatic(Reflect.type("android.app.PendingIntent"), "getBroadcast", context, 0,
          new Intent(action).setPackage(packageName), 0x02000000);
      Reflect.call(session, "setMediaButtonReceiver", pending);
      key(manager, 127);  // KEYCODE_MEDIA_PAUSE: nobody plays yet.
      short[] samples = new short[48000 * 3 / 10];
      Object track = Reflect.newInstance(Reflect.type("android.media.AudioTrack"), 3, 48000, 4, 2, samples.length * 2, 0);
      Reflect.call(track, "write", samples, 0, samples.length);
      Reflect.call(track, "play");
      key(manager, 126);  // KEYCODE_MEDIA_PLAY
      String first = player.next();
      Reflect.call(session, "setPlaybackState", state(3));
      key(manager, 127);
      String second = player.next();
      Reflect.call(track, "release");
      return first + ", " + second;
    });
    check("fin", () -> {
      Reflect.call(session, "release");
      String told = watcher.next("fin") + ", " + lists.next("0") + " active, état " + Reflect.call(controller, "getPlaybackState");
      key(manager, 126);
      return told + ", " + keys.next() + ", " + keys.next();
    });
    Reflect.call(thread, "quit");
  }
}
