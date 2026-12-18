package aa.host;

import java.io.ByteArrayOutputStream;
import java.io.InputStream;
import java.io.OutputStream;
import java.lang.reflect.Method;
import java.net.HttpURLConnection;
import java.net.InetAddress;
import java.net.ServerSocket;
import java.net.Socket;
import java.net.URL;
import java.nio.charset.StandardCharsets;

/**
 * Cronet as an application uses it, in its process once its activity is in the foreground
 * (ProcessLauncher --probe). Google's GmsCore builds its engine with
 * BaseApplicationContext.getRealCronetEngine: the provider of its Chimera module CronetDynamite
 * (libcronet of Chromium 149, loaded from the module's APK, "apk!/lib/x86_64/..."), or Cronet in
 * Java when the module fails; another application builds one with CronetEngine.Builder. The
 * engine's class tells the native implementation (org.chromium.net.impl.CronetUrlRequestContext)
 * from the Java fallback (JavaCronetEngine). A request through CronetEngine.openConnection then
 * reaches a server on the loopback (Cronet's network thread: epoll, non-blocking sockets, its
 * init thread on a Java Looper through ALooper, an eventfd and a timerfd) and reads its response.
 * Everything by reflection: the classes are the application's.
 */
public final class CronetProbe {
  private CronetProbe() {}

  interface Body {
    void run(Object app) throws Exception;
  }

  public static void run(Object app) throws Exception {
    runOnThread(app, CronetProbe::probe, 60000);
  }

  /** Runs `body` on a thread of its own (the main Looper stays free), reports a failure or a hang. */
  static void runOnThread(Object app, Body body, long millis) throws Exception {
    Throwable[] failure = {null};
    Thread t = new Thread(() -> {
      try {
        body.run(app);
      } catch (Throwable e) {
        failure[0] = e;
      }
    }, "CronetProbe");
    t.start();
    t.join(millis);
    if (t.isAlive()) {
      System.out.println("cronet : délai dépassé");
    } else if (failure[0] != null) {
      Throwable e = failure[0];
      while (e instanceof java.lang.reflect.InvocationTargetException && e.getCause() != null) e = e.getCause();
      System.out.println("cronet : échec " + e);
    }
  }

  /** The application's CronetEngine API class (org.chromium.net.CronetEngine). */
  static Class<?> api(Object app) throws Exception {
    ClassLoader loader = (ClassLoader) app.getClass().getMethod("getClassLoader").invoke(app);
    return Class.forName("org.chromium.net.CronetEngine", true, loader);
  }

  /** GmsCore's engine (getRealCronetEngine), or one from CronetEngine.Builder. */
  static Object engine(Object app) throws Exception {
    ClassLoader loader = (ClassLoader) app.getClass().getMethod("getClassLoader").invoke(app);
    Object engine = null;
    for (Class<?> c = app.getClass(); c != null && engine == null; c = c.getSuperclass()) {
      try {
        Method real = c.getDeclaredMethod("getRealCronetEngine");
        real.setAccessible(true);
        engine = real.invoke(app);
      } catch (NoSuchMethodException e) {
        // the superclass
      }
    }
    if (engine == null) {
      Class<?> builderClass = Class.forName("org.chromium.net.CronetEngine$Builder", true, loader);
      Object builder = builderClass.getConstructor(Class.forName("android.content.Context")).newInstance(app);
      engine = builderClass.getMethod("build").invoke(builder);
    }
    return engine;
  }

  private static void probe(Object app) throws Exception {
    Class<?> api = api(app);
    Object engine = engine(app);
    String summary = "aucun échange";
    System.out.println("cronet : moteur " + engine.getClass().getName() + ", version "
        + api.getMethod("getVersionString").invoke(engine));

    try (ServerSocket server = new ServerSocket(0, 1, InetAddress.getByName("127.0.0.1"))) {
      String[] request = {null};
      Thread serving = new Thread(() -> serve(server, request), "CronetProbe-serveur");
      serving.start();
      Method open = api.getMethod("openConnection", URL.class);
      HttpURLConnection conn =
          (HttpURLConnection) open.invoke(engine, new URL("http://127.0.0.1:" + server.getLocalPort() + "/sonde?x=1"));
      conn.setRequestProperty("X-Sonde", "AnyAndroid");
      int code = conn.getResponseCode();
      String body;
      try (InputStream in = conn.getInputStream()) {
        body = new String(readAll(in), StandardCharsets.UTF_8);
      }
      serving.join(10000);
      System.out.println("cronet : requête " + request[0]);
      System.out.println("cronet : réponse " + code + " " + conn.getResponseMessage() + ", type "
          + conn.getHeaderField("Content-Type") + ", corps « " + body + " »");
      conn.disconnect();
      summary = engine.getClass().getSimpleName() + " " + code + " " + body;
    }
    api.getMethod("shutdown").invoke(engine);
    System.out.println("cronet : moteur arrêté");
    // One line for the e2e test: the implementation and the exchange together.
    System.out.println("cronet : bilan " + summary);
  }

  /** One HTTP/1.1 exchange: the request line and the probe's header, then a small response. */
  private static void serve(ServerSocket server, String[] request) {
    try (Socket s = server.accept()) {
      InputStream in = s.getInputStream();
      ByteArrayOutputStream head = new ByteArrayOutputStream();
      int last4 = 0;
      while (last4 != 0x0d0a0d0a) {
        int b = in.read();
        if (b < 0) break;
        head.write(b);
        last4 = (last4 << 8) | b;
      }
      String text = head.toString("ISO-8859-1");
      String line = text.substring(0, text.indexOf("\r\n"));
      String probeHeader = null;
      for (String h : text.split("\r\n")) {
        if (h.regionMatches(true, 0, "X-Sonde:", 0, 8)) probeHeader = h.substring(8).trim();
      }
      request[0] = line + ", X-Sonde " + probeHeader;
      byte[] body = "bonjour de Cronet".getBytes(StandardCharsets.UTF_8);
      OutputStream out = s.getOutputStream();
      out.write(("HTTP/1.1 200 OK\r\nContent-Type: text/plain; charset=utf-8\r\nContent-Length: " + body.length
          + "\r\nConnection: close\r\n\r\n").getBytes(StandardCharsets.ISO_8859_1));
      out.write(body);
      out.flush();
    } catch (Exception e) {
      request[0] = "échec du serveur : " + e;
    }
  }

  static byte[] readAll(InputStream in) throws java.io.IOException {
    ByteArrayOutputStream out = new ByteArrayOutputStream();
    byte[] buf = new byte[4096];
    for (int n; (n = in.read(buf)) > 0;) out.write(buf, 0, n);
    return out.toByteArray();
  }
}
