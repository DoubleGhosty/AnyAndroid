package aa.host;

import android.net.ConnectivityManager;
import android.net.DnsResolver;
import android.net.Network;
import android.os.CancellationSignal;
import android.os.Looper;
import android.system.ErrnoException;
import android.system.Os;
import android.system.OsConstants;
import android.system.StructIfaddrs;
import android.system.StructMsghdr;
import java.io.BufferedReader;
import java.io.FileDescriptor;
import java.io.IOException;
import java.io.InputStreamReader;
import java.io.OutputStream;
import java.net.ConnectException;
import java.net.DatagramPacket;
import java.net.DatagramSocket;
import java.net.InetAddress;
import java.net.InetSocketAddress;
import java.net.NetworkInterface;
import java.net.ServerSocket;
import java.net.Socket;
import java.net.SocketException;
import java.net.SocketTimeoutException;
import java.nio.ByteBuffer;
import java.nio.charset.StandardCharsets;
import java.util.ArrayList;
import java.util.Arrays;
import java.util.Collections;
import java.util.List;
import java.util.concurrent.CountDownLatch;
import java.util.concurrent.TimeUnit;

/**
 * Self-test of libcore's sockets (G2) on AOSP's real libcore, through java.net as an application
 * uses it, on the loopback interface only: name lookups, TCP between two threads, UDP, options,
 * timeouts, a refused connection and a close while another thread is blocked. The application
 * declares android.permission.INTERNET. Each line is what Android prints.
 */
public final class NetProbe {
  private NetProbe() {}

  interface Check {
    String run() throws Throwable;
  }

  static void check(String what, Check c) {
    String result;
    try {
      result = c.run();
    } catch (Throwable t) {
      result = "échec : " + t.getClass().getName();  // messages differ from ART's
    }
    System.out.println(what + " : " + result);
  }

  static final InetAddress LOOPBACK = loopback();

  static InetAddress loopback() {
    try {
      return InetAddress.getByAddress(new byte[] {127, 0, 0, 1});
    } catch (IOException e) {
      throw new AssertionError(e);
    }
  }

  public static void main(String[] args) {
    check("localhost", () -> InetAddress.getByName("localhost") + ", " + InetAddress.getAllByName("localhost").length
        + " adresse, nom inverse " + LOOPBACK.getHostName());
    check("TCP en boucle locale", NetProbe::tcp);
    check("options de socket", () -> {
      try (Socket s = new Socket()) {
        s.setTcpNoDelay(true);
        s.setKeepAlive(true);
        s.setSoLinger(true, 5);
        s.setReuseAddress(true);
        s.setSoTimeout(1500);
        return "TCP_NODELAY " + s.getTcpNoDelay() + ", SO_KEEPALIVE " + s.getKeepAlive() + ", SO_LINGER "
            + s.getSoLinger() + ", SO_REUSEADDR " + s.getReuseAddress() + ", SO_TIMEOUT " + s.getSoTimeout();
      }
    });
    check("étiquette de trafic", () -> {
      // As GmsCore and OkHttp do: a tag for the thread, which each socket it opens then takes.
      Class<?> stats = Class.forName("android.net.TrafficStats");
      stats.getMethod("setThreadStatsTag", int.class).invoke(null, 0x1234);
      try (ServerSocket server = new ServerSocket(0, 1, LOOPBACK);
           Socket client = new Socket(LOOPBACK, server.getLocalPort());
           Socket peer = server.accept()) {
        client.getOutputStream().write(7);
        int got = peer.getInputStream().read();
        java.lang.reflect.Method tag = stats.getDeclaredMethod("native_tagSocketFd", java.io.FileDescriptor.class, int.class, int.class);
        java.lang.reflect.Method untag = stats.getDeclaredMethod("native_untagSocketFd", java.io.FileDescriptor.class);
        tag.setAccessible(true);
        untag.setAccessible(true);
        java.io.FileDescriptor fd = (java.io.FileDescriptor) Socket.class.getMethod("getFileDescriptor$").invoke(client);
        return "octet " + got + ", retirée " + untag.invoke(null, fd) + ", encore " + untag.invoke(null, fd) + ", remise "
            + tag.invoke(null, fd, 5, -1) + ", hors socket " + tag.invoke(null, java.io.FileDescriptor.out, 5, -1)
            + ", descripteur fermé " + tag.invoke(null, new java.io.FileDescriptor(), 5, -1);
      } finally {
        stats.getMethod("clearThreadStatsTag").invoke(null);
      }
    });
    check("port réservé", () -> {
      try (ServerSocket server = new ServerSocket(80, 1, LOOPBACK)) {
        return "ouvert";
      }
    });
    check("délai de lecture", () -> {
      try (ServerSocket server = new ServerSocket(0, 1, LOOPBACK);
           Socket client = new Socket(LOOPBACK, server.getLocalPort());
           Socket peer = server.accept()) {
        client.setSoTimeout(200);
        long start = System.nanoTime();
        try {
          client.getInputStream().read();
          return "lu";
        } catch (SocketTimeoutException e) {
          return "SocketTimeoutException après au moins 200 ms : " + (System.nanoTime() - start >= 200_000_000L);
        }
      }
    });
    check("connexion refusée", () -> {
      int port;
      try (ServerSocket closed = new ServerSocket(0, 1, LOOPBACK)) {
        port = closed.getLocalPort();
      }
      try (Socket s = new Socket()) {
        s.connect(new InetSocketAddress(LOOPBACK, port));
        return "connecté";
      } catch (ConnectException e) {
        return e.getClass().getSimpleName() + ", ECONNREFUSED " + e.getMessage().contains("ECONNREFUSED (Connection refused)");
      }
    });
    check("connexion avec délai", () -> {
      try (ServerSocket server = new ServerSocket(0, 1, LOOPBACK); Socket s = new Socket()) {
        s.connect(new InetSocketAddress(LOOPBACK, server.getLocalPort()), 2000);
        try (Socket peer = server.accept()) {
          return "connecté " + s.isConnected() + ", pair " + (peer.getPort() == s.getLocalPort());
        }
      }
    });
    check("fermeture pendant accept", () -> {
      ServerSocket server = new ServerSocket(0, 1, LOOPBACK);
      String[] seen = new String[1];
      Thread waiter = new Thread(() -> {
        try {
          server.accept();
          seen[0] = "accepté";
        } catch (IOException e) {
          seen[0] = e.getClass().getName() + ": " + e.getMessage();
        }
      });
      waiter.start();
      while (waiter.getState() == Thread.State.NEW) Thread.sleep(1);
      Thread.sleep(100);  // the waiter is in poll(2)
      server.close();
      waiter.join(5000);
      return seen[0] + ", fil terminé " + !waiter.isAlive();
    });
    // lo, whatever the host's adapters (which differ from one machine to another).
    check("interface lo", () -> {
      NetworkInterface lo = NetworkInterface.getByName("lo");
      List<String> addresses = new ArrayList<>();
      for (InetAddress a : Collections.list(lo.getInetAddresses())) addresses.add(a.getHostAddress());
      int entries = 0;
      for (StructIfaddrs ifa : Os.getifaddrs()) {
        if (ifa.ifa_name.equals("lo")) entries++;
      }
      return "index " + lo.getIndex() + " (if_nametoindex " + Os.if_nametoindex("lo") + "), boucle " + lo.isLoopback()
          + ", active " + lo.isUp() + ", MTU " + lo.getMTU() + ", " + addresses + ", " + entries + " entrées getifaddrs"
          + ", adresse matérielle " + lo.getHardwareAddress() + ", par adresse " + NetworkInterface.getByInetAddress(LOOPBACK).getName()
          + ", inconnue " + NetworkInterface.getByName("aa0");
    });
    check("réseau choisi", () -> {
      Network known = Network.fromNetworkHandle(100L << 32 | 0xcafed00dL);
      Network unknown = Network.fromNetworkHandle(7L << 32 | 0xcafed00dL);
      String socket = "prise " + onNetwork(known) + ", ailleurs " + onNetwork(unknown);
      Class<?> utils = Class.forName("android.net.NetworkUtils");  // ConnectivityManager needs an application
      Network before = ConnectivityManager.getProcessDefaultNetwork();
      Object refused = Reflect.callStatic(utils, "bindProcessToNetworkHandle", unknown.getNetworkHandle());
      Object chosen = Reflect.callStatic(utils, "bindProcessToNetworkHandle", known.getNetworkHandle());
      Network during = ConnectivityManager.getProcessDefaultNetwork();
      Object back = Reflect.callStatic(utils, "bindProcessToNetworkHandle", 0L);
      return socket + " ; processus " + before + ", inconnu " + refused + ", " + chosen + " " + during + ", rendu " + back + " "
          + ConnectivityManager.getProcessDefaultNetwork() + ", noms " + Reflect.callStatic(utils, "getDnsNetwork");
    });
    check("requêtes DNS brutes", () -> {
      // The answers come through the main thread's MessageQueue, as in an application.
      Thread main = new Thread(() -> {
        Looper.prepareMainLooper();
        Reflect.callStatic(Looper.class, "loop");
      });
      main.setDaemon(true);
      main.start();
      while (Looper.getMainLooper() == null) Thread.sleep(1);
      DnsResolver resolver = DnsResolver.getInstance();
      char[] label = new char[64];
      Arrays.fill(label, 'g');
      CancellationSignal signal = new CancellationSignal();
      signal.cancel();
      int[] calls = new int[1];
      resolver.rawQuery(null, new byte[10], 0, Runnable::run, signal, new DnsResolver.Callback<byte[]>() {
        @Override
        public void onAnswer(byte[] answer, int rcode) {
          calls[0]++;
        }

        @Override
        public void onError(DnsResolver.DnsException error) {
          calls[0]++;
        }
      });
      return "message mal formé : " + dns(c -> resolver.rawQuery(null, new byte[10], 0, Runnable::run, null, c)) + " ; trop long : "
          + dns(c -> resolver.rawQuery(null, new byte[5000], 0, Runnable::run, null, c)) + " ; nom trop long : "
          + dns(c -> resolver.rawQuery(null, new String(label), 1, 1, 0, Runnable::run, null, c)) + " ; annulée : " + calls[0] + " appel";
    });
    check("sendmsg et recvmsg", () -> {
      FileDescriptor fd = Os.socket(OsConstants.AF_INET, OsConstants.SOCK_DGRAM, 0);
      try {
        Os.bind(fd, LOOPBACK, 0);
        InetSocketAddress self = (InetSocketAddress) Os.getsockname(fd);
        ByteBuffer[] out = {ByteBuffer.wrap("ras".getBytes(StandardCharsets.US_ASCII)),
                            ByteBuffer.wrap("semblé".getBytes(StandardCharsets.UTF_8))};
        int sent = Os.sendmsg(fd, new StructMsghdr(self, out, null, 0), 0);
        ByteBuffer in = ByteBuffer.allocate(5);
        InetSocketAddress from = new InetSocketAddress(0);
        StructMsghdr msg = new StructMsghdr(from, new ByteBuffer[] {in}, null, 0);
        int got = Os.recvmsg(fd, msg, 0);
        return sent + " envoyés, " + got + " reçus : " + new String(in.array(), 0, got, StandardCharsets.US_ASCII) + ", MSG_TRUNC "
            + ((msg.msg_flags & OsConstants.MSG_TRUNC) != 0) + ", de " + from.getAddress() + " port " + (from.getPort() == self.getPort());
      } finally {
        Os.close(fd);
      }
    });
    // Held on one address, it is not to be had on all of them, unless both share it.
    check("port UDP déjà pris", () -> {
      String out;
      int port;
      try (DatagramSocket held = new DatagramSocket(0, LOOPBACK)) {
        port = held.getLocalPort();
        try (DatagramSocket all = new DatagramSocket(port)) {
          out = "obtenu";
        } catch (java.net.BindException e) {
          out = "refusé, EADDRINUSE " + e.getMessage().contains("EADDRINUSE");
        }
      }
      try (DatagramSocket all = new DatagramSocket(port); DatagramSocket other = new DatagramSocket(null)) {
        all.setReuseAddress(true);
        other.setReuseAddress(true);
        other.bind(new java.net.InetSocketAddress(LOOPBACK, port));
        return out + " ; libéré, puis partagé : " + (other.getLocalPort() == port);
      }
    });
    check("UDP en boucle locale", () -> {
      try (DatagramSocket a = new DatagramSocket(0, LOOPBACK); DatagramSocket b = new DatagramSocket(0, LOOPBACK)) {
        byte[] out = "datagramme".getBytes(StandardCharsets.UTF_8);
        a.send(new DatagramPacket(out, out.length, LOOPBACK, b.getLocalPort()));
        byte[] in = new byte[64];
        DatagramPacket p = new DatagramPacket(in, in.length);
        b.setSoTimeout(2000);
        b.receive(p);
        byte[] small = new byte[4];
        a.send(new DatagramPacket(out, out.length, LOOPBACK, b.getLocalPort()));
        DatagramPacket truncated = new DatagramPacket(small, small.length);
        b.receive(truncated);
        return new String(in, 0, p.getLength(), StandardCharsets.UTF_8) + " de " + p.getAddress()
            + ", port de l'émetteur " + (p.getPort() == a.getLocalPort()) + ", tronqué à " + truncated.getLength() + " : "
            + new String(small, StandardCharsets.UTF_8);
      }
    });
  }

  static String onNetwork(Network network) throws Exception {
    try (Socket socket = new Socket()) {
      network.bindSocket(socket);
      return "acceptée";
    } catch (SocketException e) {
      return e.getMessage();
    }
  }

  /** What `start` answers to its callback: the code and the number of bytes, or the error. */
  static String dns(java.util.function.Consumer<DnsResolver.Callback<byte[]>> start) throws Exception {
    String[] result = {"sans réponse"};
    CountDownLatch done = new CountDownLatch(1);
    start.accept(new DnsResolver.Callback<byte[]>() {
      @Override
      public void onAnswer(byte[] answer, int rcode) {
        result[0] = "code " + rcode + ", " + answer.length + " octets";
        done.countDown();
      }

      @Override
      public void onError(DnsResolver.DnsException error) {
        ErrnoException cause = (ErrnoException) error.getCause();
        result[0] = "erreur " + error.code + ", " + cause.getMessage();
        done.countDown();
      }
    });
    done.await(20, TimeUnit.SECONDS);
    return result[0];
  }

  // A server thread answers each line in upper case; the client half-closes and sees the end.
  static String tcp() throws Exception {
    try (ServerSocket server = new ServerSocket(0, 50, LOOPBACK)) {
      String[] seen = new String[2];
      Thread serverThread = new Thread(() -> {
        try (Socket peer = server.accept()) {
          BufferedReader in = new BufferedReader(new InputStreamReader(peer.getInputStream(), StandardCharsets.UTF_8));
          OutputStream out = peer.getOutputStream();
          String line;
          int lines = 0;
          while ((line = in.readLine()) != null) {
            out.write((line.toUpperCase() + "\n").getBytes(StandardCharsets.UTF_8));
            lines++;
          }
          seen[0] = lines + " lignes puis fin de flux";
          seen[1] = String.valueOf(peer.getInetAddress());
        } catch (IOException e) {
          seen[0] = "serveur : " + e;
        }
      });
      serverThread.start();
      try (Socket client = new Socket(LOOPBACK, server.getLocalPort())) {
        OutputStream out = client.getOutputStream();
        BufferedReader in = new BufferedReader(new InputStreamReader(client.getInputStream(), StandardCharsets.UTF_8));
        out.write("bonjour\n".getBytes(StandardCharsets.UTF_8));
        String first = in.readLine();
        byte[] big = new byte[256 * 1024];
        Arrays.fill(big, (byte) 'x');
        big[big.length - 1] = '\n';
        out.write(big);
        int echoed = in.readLine().length();
        client.shutdownOutput();
        int end = client.getInputStream().read();
        serverThread.join(10000);
        return first + ", " + echoed + " octets en écho, fin " + end + ", " + seen[0] + ", pair " + seen[1] + ", ports "
            + (client.getPort() == server.getLocalPort()) + ", local " + client.getLocalAddress();
      }
    }
  }
}
