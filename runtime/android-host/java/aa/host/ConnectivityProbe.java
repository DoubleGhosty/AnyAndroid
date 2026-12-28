package aa.host;

import android.content.BroadcastReceiver;
import android.content.Context;
import android.content.Intent;
import android.net.ConnectivityManager;
import android.net.LinkProperties;
import android.net.Network;
import android.net.NetworkCapabilities;
import java.io.IOException;
import java.net.InetAddress;
import java.net.ServerSocket;
import java.net.Socket;
import java.util.concurrent.LinkedBlockingQueue;
import java.util.concurrent.TimeUnit;

/**
 * The device's network when the PC's changes (e2e process-connectivity), as platform-demo hears it
 * through ConnectivityManager, system_server being another process: callbacks, getters, the
 * CONNECTIVITY_ACTION broadcast, requests that wait for a network, a network that comes back. The
 * PC's network is made up (ProcessLauncher.networkFromProbe): nothing is unplugged.
 */
public final class ConnectivityProbe {
  private ConnectivityProbe() {}

  private static final int NOT_METERED = 11, INTERNET = 12, VALIDATED = 16, CAPTIVE_PORTAL = 17, WIFI = 1;
  private static final String CONNECTIVITY_ACTION = "android.net.conn.CONNECTIVITY_CHANGE";
  private static final String GOOD = "hint 3 1 0", METERED = "hint 3 3 0", PORTAL = "hint 4 1 0", DOUBT = "hint 2 1 0";

  public static Object run(Object app) {
    new Thread(() -> {
      try {
        probe((Context) app);
      } catch (Throwable t) {
        t.printStackTrace(System.out);
      }
      ProcessLauncher.networkFromProbe(false, null);
      ProcessLauncher.endFromProbe();
    }, "probe").start();
    return Boolean.FALSE;
  }

  /** What a callback hears, one word each, in order. */
  private static final class Heard extends ConnectivityManager.NetworkCallback {
    final LinkedBlockingQueue<String> events = new LinkedBlockingQueue<>();

    @Override
    public void onAvailable(Network network) {
      events.add("disponible " + network);
    }

    @Override
    public void onLost(Network network) {
      events.add("perdu " + network);
    }

    @Override
    public void onUnavailable() {
      events.add("indisponible");
    }

    @Override
    public void onCapabilitiesChanged(Network network, NetworkCapabilities nc) {
      events.add("capacités" + (has(nc, VALIDATED) ? "" : " sans Internet") + (has(nc, CAPTIVE_PORTAL) ? " portail" : "")
          + (has(nc, NOT_METERED) ? "" : " facturé"));
    }

    @Override
    public void onLinkPropertiesChanged(Network network, LinkProperties lp) {
      events.add("liens " + Reflect.call(lp, "getDnsServers"));
    }

    @Override
    public void onBlockedStatusChanged(Network network, boolean blocked) {
      events.add("bloqué " + blocked);
    }

    /** The next `count` events, at most 10 s for each. */
    String next(int count) throws InterruptedException {
      StringBuilder out = new StringBuilder();
      for (int i = 0; i < count; i++) {
        String event = events.poll(10, TimeUnit.SECONDS);
        out.append(i == 0 ? "" : ", ").append(event == null ? "(rien)" : event);
        if (event == null) break;
      }
      return out.toString();
    }
  }

  static boolean has(Object nc, int capability) {
    return (Boolean) Reflect.call(nc, "hasCapability", capability);
  }

  /** The PC on a network of a house, as host_network.cpp says it. */
  private static void house(String hint, String dns, String... more) {
    String[] state = {"interface eth0 1500 100007", hint, "address 192.168.50.10/24", "address fe80::1234/64",
        "gateway4 192.168.50.1", "dns " + dns, "dns 2001:db8::53", "domains maison.test"};
    String[] all = java.util.Arrays.copyOf(state, state.length + more.length);
    System.arraycopy(more, 0, all, state.length, more.length);
    ProcessLauncher.networkFromProbe(true, all);
  }

  private static void offline() {
    ProcessLauncher.networkFromProbe(true, null);
  }

  private static Object request(int capability, int transport) {
    Object b = Reflect.newInstance(Reflect.type("android.net.NetworkRequest$Builder"));
    if (capability >= 0) Reflect.call(b, "addCapability", capability);
    if (transport >= 0) Reflect.call(b, "addTransportType", transport);
    return Reflect.call(b, "build");
  }

  private static String getters(Object cm) {
    Object active = Reflect.call(cm, "getActiveNetwork");
    Object info = Reflect.call(cm, "getActiveNetworkInfo");
    return "actif " + active + ", info " + (info == null ? null : Reflect.call(info, "getState")) + ", Ethernet "
        + Reflect.call(Reflect.call(cm, "getNetworkInfo", 9), "getState") + ", réseaux "
        + ((Object[]) Reflect.call(cm, "getAllNetworks")).length + ", facturé " + Reflect.call(cm, "isActiveNetworkMetered");
  }

  /** The sticky CONNECTIVITY_ACTION, once it says `connected` (at most 10 s). */
  private static String sticky(Context app, boolean connected) throws InterruptedException {
    Object filter = Reflect.newInstance(Reflect.type("android.content.IntentFilter"), CONNECTIVITY_ACTION);
    for (int i = 0; i < 100; i++) {
      Object intent = Reflect.call(app, "registerReceiver", null, filter);
      Object info = intent == null ? null : Reflect.call(intent, "getParcelableExtra", "networkInfo");
      if (info != null && (Boolean) Reflect.call(info, "isConnected") == connected) {
        return Reflect.call(info, "getTypeName") + " " + Reflect.call(info, "getState") + ", type "
            + Reflect.call(intent, "getIntExtra", "networkType", -1) + ", sans connexion "
            + Reflect.call(intent, "getBooleanExtra", "noConnectivity", false) + ", Internet "
            + Reflect.call(intent, "getIntExtra", "inetCondition", -1);
      }
      Thread.sleep(100);
    }
    return "jamais reçue";
  }

  /** Answers `codes`, one per connection: what a check of the Internet meets. */
  private static ServerSocket answering(int... codes) throws IOException {
    ServerSocket server = new ServerSocket(0, 5, InetAddress.getByName("127.0.0.1"));
    Thread t = new Thread(() -> {
      try {
        for (int code : codes) {
          try (Socket s = server.accept()) {
            java.io.InputStream in = s.getInputStream();
            for (int last = 0; last != 0x0d0a0d0a; ) {
              int b = in.read();
              if (b < 0) break;
              last = last << 8 | b;
            }
            s.getOutputStream().write(("HTTP/1.1 " + code + " X\r\nContent-Length: 0\r\nConnection: close\r\n\r\n").getBytes("US-ASCII"));
          }
        }
      } catch (IOException e) {
        System.out.println("serveur : " + e);
      }
    }, "server");
    t.setDaemon(true);
    t.start();
    return server;
  }

  private static void probe(Context app) throws Exception {
    Object cm = Reflect.call(app, "getSystemService", "connectivity");
    house(GOOD, "192.168.50.1");
    // The state the run began with had another interface, or none: this one is a new network.
    for (int i = 0; i < 100 && !String.valueOf(Reflect.call(cm, "getActiveNetwork")).equals("101"); i++) Thread.sleep(100);
    Heard main = new Heard();
    Reflect.call(cm, "registerDefaultNetworkCallback", main);
    System.out.println("inscription : " + main.next(4));
    System.out.println("liens : " + Reflect.call(cm, "getLinkProperties", Reflect.call(cm, "getActiveNetwork")));
    System.out.println("en ligne : " + getters(cm) + " ; diffusion : " + sticky(app, true));
    Heard free = new Heard();
    Reflect.call(cm, "registerNetworkCallback", request(NOT_METERED, -1), free);
    System.out.println("écoute d'un réseau non facturé : " + free.next(4));

    house(GOOD, "9.9.9.9");
    System.out.println("autre serveur DNS : " + main.next(1) + " ; " + free.next(1));
    house(METERED, "9.9.9.9");
    System.out.println("connexion limitée : " + main.next(1) + " ; " + free.next(1) + " ; " + getters(cm));
    house(PORTAL, "9.9.9.9");
    System.out.println("page de connexion : " + main.next(1) + " ; " + free.next(4));
    try (ServerSocket server = answering(500, 204)) {
      house(DOUBT, "9.9.9.9", "probe http://127.0.0.1:" + server.getLocalPort() + "/generate_204");
      System.out.println("Windows doute, puis Internet répond : " + main.next(2) + " ; " + free.next(2));
    }
    try (ServerSocket server = answering(302)) {
      house(DOUBT, "9.9.9.9", "probe http://127.0.0.1:" + server.getLocalPort() + "/generate_204");
      System.out.println("Windows doute, une redirection répond : " + main.next(1) + " ; " + free.next(1));
    }

    offline();
    System.out.println("PC débranché : " + main.next(1) + " ; " + free.next(1) + " ; " + getters(cm));
    System.out.println("diffusion : " + sticky(app, false));
    Heard waits = new Heard();
    Reflect.call(cm, "requestNetwork", request(INTERNET, -1), waits, 300);
    System.out.println("demande de 300 ms sans réseau : " + waits.next(1));
    Heard patient = new Heard();
    Reflect.call(cm, "requestNetwork", request(INTERNET, -1), patient);
    LinkedBlockingQueue<String> intents = new LinkedBlockingQueue<>();
    BroadcastReceiver receiver = new BroadcastReceiver() {
      @Override
      public void onReceive(Context context, Intent intent) {
        intents.add("réseau " + Reflect.call(intent, "getParcelableExtra", "android.net.extra.NETWORK") + ", demande "
            + (Reflect.call(intent, "getParcelableExtra", "android.net.extra.NETWORK_REQUEST") != null));
      }
    };
    Reflect.call(app, "registerReceiver", receiver,
        Reflect.newInstance(Reflect.type("android.content.IntentFilter"), "aa.RESEAU"), 4 /* RECEIVER_NOT_EXPORTED */);
    Object operation = Reflect.callStatic(Reflect.type("android.app.PendingIntent"), "getBroadcast", app, 0,
        new Intent("aa.RESEAU").setPackage("com.anyandroid.samples.platform"), 0x02000000 /* FLAG_MUTABLE */);
    Reflect.call(cm, "registerNetworkCallback", request(INTERNET, -1), operation);

    house(GOOD, "192.168.50.1");
    System.out.println("PC rebranché : " + main.next(4) + " ; demande en attente : " + patient.next(4));
    String intent = intents.poll(10, TimeUnit.SECONDS);
    System.out.println("intention : " + intent + " ; diffusion : " + sticky(app, true));
    Heard wifi = new Heard();
    Reflect.call(cm, "requestNetwork", request(-1, WIFI), wifi, 300);
    System.out.println("demande de Wi-Fi : " + wifi.next(1));

    Object network = Reflect.call(cm, "getActiveNetwork");
    boolean bound = (Boolean) Reflect.call(cm, "bindProcessToNetwork", network);
    System.out.println("processus lié : " + bound + ", " + Reflect.call(cm, "getBoundNetworkForProcess") + ", délié "
        + Reflect.call(cm, "bindProcessToNetwork", (Object) null));

    Reflect.call(cm, "unregisterNetworkCallback", (Object) main);
    free.events.clear();
    offline();
    System.out.println("après désinscription : " + free.next(1) + ", l'autre " + main.events);
  }
}
