package aa.host;

import java.io.File;
import java.io.FileInputStream;
import java.io.InputStream;
import java.lang.reflect.Method;
import java.net.HttpURLConnection;
import java.net.URL;
import java.nio.charset.StandardCharsets;
import java.util.regex.Matcher;
import java.util.regex.Pattern;

/**
 * Native Cronet on the real network (it needs one; not part of ctest): GmsCore's engine
 * (CronetProbe.engine) asks https://www.google.com/generate_204 twice, its NetLog on. The first
 * request goes over TCP and TLS (Chromium's BoringSSL; names through the system resolver, the
 * bionic shims' getaddrinfo) and learns from alt-svc that the server speaks HTTP/3; the next ones
 * go over QUIC (UDP), once its handshake is done. The probe reports each response and, from the
 * NetLog, the requests sent over HTTP/2 and over QUIC, the system resolutions, the TLS handshakes,
 * the completed QUIC handshakes and the QUIC packets.
 */
public final class CronetRemoteProbe {
  private CronetRemoteProbe() {}

  public static void run(Object app) throws Exception {
    CronetProbe.runOnThread(app, CronetRemoteProbe::probe, 120000);
  }

  private static void probe(Object app) throws Exception {
    Class<?> api = CronetProbe.api(app);
    Object engine = CronetProbe.engine(app);
    System.out.println("cronet distant : moteur " + engine.getClass().getName());
    File cache = (File) app.getClass().getMethod("getCacheDir").invoke(app);
    File log = new File(cache, "cronet-netlog.json");
    api.getMethod("startNetLogToFile", String.class, boolean.class).invoke(engine, log.getPath(), false);
    Method open = api.getMethod("openConnection", URL.class);
    for (int i = 1; i <= 4; i++) {
      HttpURLConnection conn = (HttpURLConnection) open.invoke(engine, new URL("https://www.google.com/generate_204"));
      int code = conn.getResponseCode();
      String altSvc = conn.getHeaderField("alt-svc");
      System.out.println("cronet distant : requête " + i + " : " + code + ", alt-svc "
          + (altSvc == null ? "absent" : altSvc.substring(0, Math.min(altSvc.length(), 24))));
      conn.disconnect();
      Thread.sleep(1500);  // the alt-svc entry and the QUIC session settle between requests
    }
    api.getMethod("stopNetLog").invoke(engine);
    String text;
    try (InputStream in = new FileInputStream(log)) {
      text = new String(CronetProbe.readAll(in), StandardCharsets.UTF_8);
    }
    int h2 = count(text, "HTTP_TRANSACTION_HTTP2_SEND_REQUEST_HEADERS");
    int h3 = count(text, "HTTP_TRANSACTION_QUIC_SEND_REQUEST_HEADERS");
    int handshakes = count(text, "QUIC_SESSION_HANDSHAKE_DONE_FRAME_RECEIVED");
    System.out.println("cronet distant : NetLog " + text.length() + " octets ; requêtes en HTTP/2 " + h2
        + ", en QUIC " + h3 + " ; résolutions système " + count(text, "HOST_RESOLVER_SYSTEM_TASK")
        + ", poignées de main TLS " + count(text, "SSL_CONNECT") + ", QUIC " + handshakes
        + " ; paquets QUIC envoyés " + count(text, "QUIC_SESSION_PACKET_SENT") + ", reçus "
        + count(text, "QUIC_SESSION_PACKET_RECEIVED"));
    // One line for the e2e test (AA_NETWORK_TESTS): HTTPS answered, then HTTP/3 after its handshake.
    System.out.println("cronet distant : bilan " + (h2 > 0 ? "https" : "-") + " " + (h3 > 0 && handshakes > 0 ? "quic" : "-"));
    api.getMethod("shutdown").invoke(engine);
  }

  /**
   * The events of a type in a NetLog: its number in constants.logEventTypes, then the events
   * ({"type":n,...}) that carry it, as Chromium's netlog-viewer counts them.
   */
  static int count(String netlog, String type) {
    Matcher id = Pattern.compile("\"" + type + "\":(\\d+)").matcher(netlog);
    if (!id.find()) return -1;
    Matcher events = Pattern.compile("\"type\":" + id.group(1) + "[,}]").matcher(netlog);
    int n = 0;
    while (events.find()) n++;
    return n;
  }
}
