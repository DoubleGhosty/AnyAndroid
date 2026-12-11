package aa.host;

import java.io.BufferedReader;
import java.io.IOException;
import java.io.InputStream;
import java.io.InputStreamReader;
import java.io.OutputStream;
import java.net.HttpURLConnection;
import java.net.InetAddress;
import java.net.Socket;
import java.net.URL;
import java.nio.ByteBuffer;
import java.nio.charset.StandardCharsets;
import java.security.KeyFactory;
import java.security.KeyPair;
import java.security.KeyPairGenerator;
import java.security.MessageDigest;
import java.security.Principal;
import java.security.PrivateKey;
import java.security.SecureRandom;
import java.security.Signature;
import java.security.cert.CertificateException;
import java.security.cert.CertificateFactory;
import java.security.cert.X509Certificate;
import java.security.spec.ECGenParameterSpec;
import java.security.spec.PKCS8EncodedKeySpec;
import java.util.Arrays;
import java.util.Base64;
import javax.crypto.Cipher;
import javax.crypto.KeyAgreement;
import javax.crypto.Mac;
import javax.crypto.spec.GCMParameterSpec;
import javax.crypto.spec.IvParameterSpec;
import javax.crypto.spec.SecretKeySpec;
import javax.net.ssl.HttpsURLConnection;
import javax.net.ssl.KeyManager;
import javax.net.ssl.SSLContext;
import javax.net.ssl.SSLEngine;
import javax.net.ssl.SSLEngineResult;
import javax.net.ssl.SSLServerSocket;
import javax.net.ssl.SSLSocket;
import javax.net.ssl.TrustManager;
import javax.net.ssl.X509KeyManager;
import javax.net.ssl.X509TrustManager;

/**
 * Self-test of conscrypt (libjavacrypto on BoringSSL) through the JCA and JSSE APIs an application
 * uses: digests, MAC, ciphers, signatures, key agreement, then TLS between a client and a server of
 * the same process, through SSLEngine, over sockets on the loopback, and HTTPS with
 * HttpsURLConnection. The server's key and self-signed certificate (EC P-256, CN and IP
 * 127.0.0.1) are fixed below; the client trusts that certificate only. The application declares
 * android.permission.INTERNET. Each line is what Android prints.
 */
public final class CryptoProbe {
  private CryptoProbe() {}

  interface Check {
    String run() throws Throwable;
  }

  static void check(String what, Check c) {
    String result;
    try {
      result = c.run();
    } catch (Throwable t) {
      result = "échec : " + t;
    }
    System.out.println(what + " : " + result);
  }

  static final byte[] KEY_PKCS8 = Base64.getDecoder().decode(
      "MIGHAgEAMBMGByqGSM49AgEGCCqGSM49AwEHBG0wawIBAQQgG/TBNjwaTtlgiggpUgFOG9eKn9sIcDwUC1iiaPaxCj+h"
          + "RANCAASTyi6CasBuLTImUuVChmp7qfmKYLzR0FwueRBvVOihyyH8ctN/qBKkYOUhjODc/iaxdmGOklSRDiqlYp9w"
          + "LlmB");
  static final byte[] CERT_DER = Base64.getDecoder().decode(
      "MIIBfDCCASOgAwIBAgIBATAKBggqhkjOPQQDAjAUMRIwEAYDVQQDDAkxMjcuMC4wLjEwIBcNMjYxMjExMDAxNDE5WhgP"
          + "MjEyNjExMTcwMDE0MTlaMBQxEjAQBgNVBAMMCTEyNy4wLjAuMTBZMBMGByqGSM49AgEGCCqGSM49AwEHA0IABJPK"
          + "LoJqwG4tMiZS5UKGanup+YpgvNHQXC55EG9U6KHLIfxy03+oEqRg5SGM4Nz+JrF2YY6SVJEOKqVin3AuWYGjZDBi"
          + "MB0GA1UdDgQWBBQWQS2vad8xNXSXCPnAh0M1Txh0uDAfBgNVHSMEGDAWgBQWQS2vad8xNXSXCPnAh0M1Txh0uDAP"
          + "BgNVHRMBAf8EBTADAQH/MA8GA1UdEQQIMAaHBH8AAAEwCgYIKoZIzj0EAwIDRwAwRAIgeFr9nJD3OTBYAUppI8uv"
          + "Xn5dvuhg1+jNj5qP7JsZrXICIBU0/5tMXkeDGo3rQYUcD9KZ9szCL3+iMaKE52vJzXMV");

  static String hex(byte[] b) {
    StringBuilder s = new StringBuilder();
    for (byte x : b) s.append(String.format("%02x", x & 0xff));
    return s.toString();
  }

  static byte[] bytes(String s) {
    return s.getBytes(StandardCharsets.UTF_8);
  }

  static byte[] seq(int n, int start) {
    byte[] b = new byte[n];
    for (int i = 0; i < n; i++) b[i] = (byte) (start + i);
    return b;
  }

  public static void main(String[] args) throws Exception {
    check("SHA-256 de « abc »", () -> {
      MessageDigest md = MessageDigest.getInstance("SHA-256");
      return hex(md.digest(bytes("abc"))) + " (" + md.getProvider().getName() + ")";
    });
    check("SHA-512 de « abc », 16 premiers octets", () -> hex(Arrays.copyOf(
        MessageDigest.getInstance("SHA-512").digest(bytes("abc")), 16)));
    check("HMAC-SHA256", () -> {
      Mac mac = Mac.getInstance("HmacSHA256");
      mac.init(new SecretKeySpec(bytes("key"), "HmacSHA256"));
      return hex(mac.doFinal(bytes("The quick brown fox jumps over the lazy dog"))) + " ("
          + mac.getProvider().getName() + ")";
    });
    check("AES-128-GCM", () -> {
      SecretKeySpec key = new SecretKeySpec(seq(16, 0), "AES");
      GCMParameterSpec iv = new GCMParameterSpec(128, seq(12, 0x10));
      Cipher c = Cipher.getInstance("AES/GCM/NoPadding");
      c.init(Cipher.ENCRYPT_MODE, key, iv);
      c.updateAAD(bytes("en-tête"));
      byte[] sealed = c.doFinal(bytes("Bonjour, Android 17"));
      Cipher d = Cipher.getInstance("AES/GCM/NoPadding");
      d.init(Cipher.DECRYPT_MODE, key, iv);
      d.updateAAD(bytes("en-tête"));
      String back = new String(d.doFinal(sealed), StandardCharsets.UTF_8);
      sealed[0] ^= 1;
      d.init(Cipher.DECRYPT_MODE, key, iv);
      d.updateAAD(bytes("en-tête"));
      String forged;
      try {
        d.doFinal(sealed);
        forged = "accepté";
      } catch (javax.crypto.AEADBadTagException e) {
        forged = "refusé (AEADBadTagException)";
      }
      sealed[0] ^= 1;
      return hex(sealed) + ", déchiffré « " + back + " », altéré " + forged + " (" + c.getProvider().getName()
          + ")";
    });
    check("AES-256-CBC PKCS5", () -> {
      Cipher c = Cipher.getInstance("AES/CBC/PKCS5Padding");
      c.init(Cipher.ENCRYPT_MODE, new SecretKeySpec(seq(32, 0x20), "AES"), new IvParameterSpec(seq(16, 0x40)));
      byte[] out = c.doFinal(bytes("vingt-trois octets ici."));
      return out.length + " octets, " + hex(out);
    });
    check("ChaCha20-Poly1305", () -> {
      Cipher c = Cipher.getInstance("ChaCha20/Poly1305/NoPadding");
      c.init(Cipher.ENCRYPT_MODE, new SecretKeySpec(seq(32, 0x50), "ChaCha20"), new IvParameterSpec(seq(12, 0x70)));
      return hex(c.doFinal(bytes("chacha")));
    });
    check("SecureRandom", () -> {
      SecureRandom r = new SecureRandom();
      byte[] a = new byte[32];
      byte[] b = new byte[32];
      r.nextBytes(a);
      r.nextBytes(b);
      return r.getAlgorithm() + ", deux tirages différents " + !Arrays.equals(a, b);
    });
    check("RSA 2048, SHA256withRSA", () -> {
      KeyPairGenerator g = KeyPairGenerator.getInstance("RSA");
      g.initialize(2048);
      KeyPair kp = g.generateKeyPair();
      Signature s = Signature.getInstance("SHA256withRSA");
      s.initSign(kp.getPrivate());
      s.update(bytes("message"));
      byte[] sig = s.sign();
      s.initVerify(kp.getPublic());
      s.update(bytes("message"));
      boolean ok = s.verify(sig);
      s.initVerify(kp.getPublic());
      s.update(bytes("massage"));
      Cipher c = Cipher.getInstance("RSA/ECB/OAEPWithSHA-1AndMGF1Padding");
      c.init(Cipher.ENCRYPT_MODE, kp.getPublic());
      byte[] enc = c.doFinal(bytes("secret"));
      c.init(Cipher.DECRYPT_MODE, kp.getPrivate());
      return "signature " + sig.length + " octets, vérifiée " + ok + ", autre message " + s.verify(sig)
          + ", OAEP « " + new String(c.doFinal(enc), StandardCharsets.UTF_8) + " »";
    });
    check("EC P-256, ECDSA et ECDH", () -> {
      KeyPairGenerator g = KeyPairGenerator.getInstance("EC");
      g.initialize(new ECGenParameterSpec("secp256r1"));
      KeyPair a = g.generateKeyPair();
      KeyPair b = g.generateKeyPair();
      Signature s = Signature.getInstance("SHA256withECDSA");
      s.initSign(a.getPrivate());
      s.update(bytes("message"));
      byte[] sig = s.sign();
      s.initVerify(a.getPublic());
      s.update(bytes("message"));
      KeyAgreement ka = KeyAgreement.getInstance("ECDH");
      ka.init(a.getPrivate());
      ka.doPhase(b.getPublic(), true);
      byte[] ab = ka.generateSecret();
      ka.init(b.getPrivate());
      ka.doPhase(a.getPublic(), true);
      byte[] ba = ka.generateSecret();
      return "signature vérifiée " + s.verify(sig) + ", secret commun " + ab.length + " octets, égal "
          + Arrays.equals(ab, ba);
    });
    check("clé PKCS#8 et certificat X.509", () -> {
      X509Certificate cert = certificate();
      PrivateKey key = privateKey();
      Signature s = Signature.getInstance("SHA256withECDSA");
      s.initSign(key);
      s.update(bytes("lié"));
      byte[] sig = s.sign();
      s.initVerify(cert.getPublicKey());
      s.update(bytes("lié"));
      cert.verify(cert.getPublicKey());
      return cert.getSubjectX500Principal().getName() + ", série " + cert.getSerialNumber() + ", "
          + cert.getSigAlgName() + ", autosigné vérifié, clé et certificat liés " + s.verify(sig);
    });

    SSLContext tls = context();
    check("TLS par SSLEngine", () -> engineHandshake(tls));
    check("TLS par sockets sur la boucle locale", () -> socketExchange(tls));
    check("HTTPS par HttpsURLConnection", () -> https(tls));
    check("TLS par sockets sur descripteur (ConscryptFileDescriptorSocket)", () -> {
      Class<?> conscrypt = Class.forName("com.android.org.conscrypt.Conscrypt");
      conscrypt.getMethod("setUseEngineSocketByDefault", boolean.class).invoke(null, false);
      try {
        SSLContext fd = context();
        return socketExchange(fd) + ", socket " + ((SSLSocket) fd.getSocketFactory().createSocket()).getClass().getSimpleName();
      } finally {
        conscrypt.getMethod("setUseEngineSocketByDefault", boolean.class).invoke(null, true);
      }
    });
    check("HTTPS, certificat non reconnu", () -> {
      SSLContext other = SSLContext.getInstance("TLS");
      other.init(null, null, null);  // the system's trust store only
      return https(other);
    });
  }

  static X509Certificate certificate() throws CertificateException {
    return (X509Certificate) CertificateFactory.getInstance("X.509")
        .generateCertificate(new java.io.ByteArrayInputStream(CERT_DER));
  }

  static PrivateKey privateKey() throws Exception {
    return KeyFactory.getInstance("EC").generatePrivate(new PKCS8EncodedKeySpec(KEY_PKCS8));
  }

  /** A context whose server presents the fixed certificate and whose client trusts only it. */
  static SSLContext context() throws Exception {
    final X509Certificate cert = certificate();
    final PrivateKey key = privateKey();
    X509KeyManager km = new X509KeyManager() {
      @Override
      public String[] getClientAliases(String keyType, Principal[] issuers) {
        return null;
      }

      @Override
      public String chooseClientAlias(String[] keyType, Principal[] issuers, Socket socket) {
        return null;
      }

      @Override
      public String[] getServerAliases(String keyType, Principal[] issuers) {
        return new String[] {"serveur"};
      }

      @Override
      public String chooseServerAlias(String keyType, Principal[] issuers, Socket socket) {
        return keyType.startsWith("EC") ? "serveur" : null;
      }

      @Override
      public X509Certificate[] getCertificateChain(String alias) {
        return new X509Certificate[] {cert};
      }

      @Override
      public PrivateKey getPrivateKey(String alias) {
        return key;
      }
    };
    X509TrustManager tm = new X509TrustManager() {
      @Override
      public void checkClientTrusted(X509Certificate[] chain, String authType) throws CertificateException {
        throw new CertificateException("pas de certificat client");
      }

      @Override
      public void checkServerTrusted(X509Certificate[] chain, String authType) throws CertificateException {
        if (chain.length == 0 || !chain[0].equals(cert)) throw new CertificateException("certificat inconnu");
      }

      @Override
      public X509Certificate[] getAcceptedIssuers() {
        return new X509Certificate[] {cert};
      }
    };
    SSLContext c = SSLContext.getInstance("TLS");
    c.init(new KeyManager[] {km}, new TrustManager[] {tm}, null);
    return c;
  }

  static String engineHandshake(SSLContext tls) throws Exception {
    SSLEngine client = tls.createSSLEngine("127.0.0.1", 443);
    client.setUseClientMode(true);
    SSLEngine server = tls.createSSLEngine();
    server.setUseClientMode(false);
    int size = Math.max(client.getSession().getPacketBufferSize(), server.getSession().getPacketBufferSize());
    ByteBuffer toServer = ByteBuffer.allocate(size * 4);
    ByteBuffer toClient = ByteBuffer.allocate(size * 4);
    ByteBuffer clientApp = ByteBuffer.allocate(size * 4);
    ByteBuffer serverApp = ByteBuffer.allocate(size * 4);
    ByteBuffer clientOut = ByteBuffer.wrap(bytes("du client"));
    ByteBuffer serverOut = ByteBuffer.wrap(bytes("du serveur"));
    client.beginHandshake();
    server.beginHandshake();
    for (int round = 0; round < 50; round++) {
      step(client, clientOut, toServer);
      step(server, serverOut, toClient);
      toServer.flip();
      read(server, toServer, serverApp);
      toServer.compact();
      toClient.flip();
      read(client, toClient, clientApp);
      toClient.compact();
      if (clientApp.position() > 0 && serverApp.position() > 0 && !clientOut.hasRemaining()
          && !serverOut.hasRemaining()) {
        break;
      }
    }
    clientApp.flip();
    serverApp.flip();
    return client.getSession().getProtocol() + ", " + client.getSession().getCipherSuite() + ", le serveur reçoit « "
        + StandardCharsets.UTF_8.decode(serverApp) + " », le client « " + StandardCharsets.UTF_8.decode(clientApp)
        + " »";
  }

  static void step(SSLEngine e, ByteBuffer app, ByteBuffer net) throws Exception {
    for (int i = 0; i < 8; i++) {
      SSLEngineResult.HandshakeStatus hs = e.getHandshakeStatus();
      if (hs == SSLEngineResult.HandshakeStatus.NEED_TASK) {
        Runnable r;
        while ((r = e.getDelegatedTask()) != null) r.run();
        continue;
      }
      if (hs == SSLEngineResult.HandshakeStatus.NEED_UNWRAP) return;
      SSLEngineResult res = e.wrap(app, net);
      if (res.bytesProduced() == 0) return;
    }
  }

  static void read(SSLEngine e, ByteBuffer net, ByteBuffer app) throws Exception {
    while (net.hasRemaining()) {
      SSLEngineResult res = e.unwrap(net, app);
      if (e.getHandshakeStatus() == SSLEngineResult.HandshakeStatus.NEED_TASK) {
        Runnable r;
        while ((r = e.getDelegatedTask()) != null) r.run();
      }
      if (res.getStatus() != SSLEngineResult.Status.OK || res.bytesConsumed() == 0) return;
    }
  }

  /** A server thread answering one HTTP request per connection with a fixed body. */
  static final class Server extends Thread {
    final SSLServerSocket socket;
    final int requests;
    volatile String seen = "";

    Server(SSLContext tls, int requests) throws IOException {
      socket = (SSLServerSocket) tls.getServerSocketFactory().createServerSocket(0, 4, InetAddress.getByName("127.0.0.1"));
      this.requests = requests;
      setDaemon(true);
    }

    @Override
    public void run() {
      try {
        for (int i = 0; i < requests; i++) {
          try (SSLSocket s = (SSLSocket) socket.accept()) {
            BufferedReader in = new BufferedReader(new InputStreamReader(s.getInputStream(), StandardCharsets.UTF_8));
            String first = in.readLine();
            String line;
            while ((line = in.readLine()) != null && !line.isEmpty()) {}
            seen = first;
            byte[] body = bytes("Bonjour de conscrypt");
            OutputStream out = s.getOutputStream();
            out.write(bytes("HTTP/1.1 200 OK\r\nContent-Type: text/plain\r\nContent-Length: " + body.length
                + "\r\nConnection: close\r\n\r\n"));
            out.write(body);
            out.flush();
          } catch (IOException e) {
            seen = "échec du serveur : " + e.getClass().getName();
          }
        }
      } finally {
        try {
          socket.close();
        } catch (IOException e) {
          // closing
        }
      }
    }
  }

  static String socketExchange(SSLContext tls) throws Exception {
    Server server = new Server(tls, 1);
    server.start();
    try (SSLSocket s = (SSLSocket) tls.getSocketFactory().createSocket("127.0.0.1", server.socket.getLocalPort())) {
      s.startHandshake();
      OutputStream out = s.getOutputStream();
      out.write(bytes("GET /socket HTTP/1.1\r\nHost: 127.0.0.1\r\n\r\n"));
      out.flush();
      String response = new String(readAll(s.getInputStream()), StandardCharsets.UTF_8);
      server.join(10000);
      return s.getSession().getProtocol() + ", " + s.getSession().getCipherSuite() + ", pair "
          + ((X509Certificate) s.getSession().getPeerCertificates()[0]).getSubjectX500Principal().getName()
          + ", le serveur lit « " + server.seen + " », réponse " + response.substring(0, response.indexOf('\r'))
          + " / « " + response.substring(response.indexOf("\r\n\r\n") + 4) + " »";
    }
  }

  static byte[] readAll(InputStream in) throws IOException {
    java.io.ByteArrayOutputStream b = new java.io.ByteArrayOutputStream();
    byte[] buf = new byte[512];
    int n;
    while ((n = in.read(buf)) > 0) b.write(buf, 0, n);
    return b.toByteArray();
  }

  static String https(SSLContext clientContext) throws Exception {
    Server server = new Server(context(), 1);
    server.start();
    URL url = new URL("https://127.0.0.1:" + server.socket.getLocalPort() + "/bonjour?x=1");
    HttpsURLConnection c = (HttpsURLConnection) url.openConnection();
    c.setSSLSocketFactory(clientContext.getSocketFactory());
    c.setConnectTimeout(10000);
    c.setReadTimeout(10000);
    try {
      int code = c.getResponseCode();
      String body = new String(readAll(c.getInputStream()), StandardCharsets.UTF_8);
      return code + " " + c.getResponseMessage() + ", " + c.getHeaderField("Content-Type") + ", « " + body
          + " », suite " + c.getCipherSuite() + ", le serveur lit « " + server.seen + " »";
    } finally {
      c.disconnect();
      server.join(10000);
    }
  }

  static {
    // HttpURLConnection is used through HttpsURLConnection only.
    HttpURLConnection.setFollowRedirects(false);
  }
}
