package aa.host;

import android.os.Bundle;
import java.nio.charset.StandardCharsets;
import java.nio.file.Files;
import java.nio.file.Paths;
import java.util.concurrent.CompletableFuture;
import java.util.concurrent.TimeUnit;
import org.json.JSONObject;

/**
 * Registers fcm-demo with Firebase Cloud Messaging as firebase-messaging does, without its library, then lets it wait
 * for messages (by hand: a Firebase project and the network are needed). The project's google-services.json is pushed to
 * {@link #CONFIG}. Two steps: a Firebase installation (FirebaseInstallationServiceClient.createFirebaseInstallation),
 * then the token asked of GmsCore's service com.google.android.c2dm.intent.REGISTER (GmsRpc, MessengerIpcClient). The
 * token it prints is the address to give to the console's "Send test message". A refused registration ends the run.
 */
public final class FcmProbe {
  private FcmProbe() {}

  static final String CONFIG = "/data/local/tmp/google-services.json";
  private static final String GMS = "com.google.android.gms";
  /** Context.BIND_AUTO_CREATE. */
  private static final int BIND_AUTO_CREATE = 1;

  public static Object run(Object application) {
    new Thread(() -> {
      try {
        register(application);
      } catch (Throwable t) {
        System.out.println("fcm : échec " + t);
        t.printStackTrace();
        ProcessLauncher.endFromProbe();
      }
    }, "FcmProbe").start();
    return Boolean.FALSE;
  }

  private static void register(Object application) throws Exception {
    String packageName = (String) Reflect.call(application, "getPackageName");
    JSONObject config = new JSONObject(new String(Files.readAllBytes(Paths.get(CONFIG)), StandardCharsets.UTF_8));
    JSONObject project = config.optJSONObject("project_info");
    JSONObject client = null;
    for (int i = 0; i < config.optJSONArray("client").length(); i++) {
      JSONObject c = (JSONObject) config.optJSONArray("client").get(i);
      JSONObject info = c.optJSONObject("client_info");
      if (packageName.equals(info.optJSONObject("android_client_info").optString("package_name"))) client = c;
    }
    if (client == null) throw new IllegalStateException("google-services.json : pas d'application " + packageName);
    String appId = client.optJSONObject("client_info").optString("mobilesdk_app_id");
    String key = ((JSONObject) client.optJSONArray("api_key").get(0)).optString("current_key");
    String sender = project.optString("project_number");

    // RandomFidGenerator: 22 characters of base64url, the first four bits 0111.
    byte[] random = new byte[17];
    new java.security.SecureRandom().nextBytes(random);
    random[0] = (byte) (0x70 | (random[0] & 0x0F));
    String fid = java.util.Base64.getUrlEncoder().encodeToString(random).substring(0, 22);
    JSONObject installation = post("https://firebaseinstallations.googleapis.com/v1/projects/" + project.optString("project_id")
        + "/installations", packageName, key, "{\"fid\":" + JSONObject.quote(fid) + ",\"appId\":" + JSONObject.quote(appId)
        + ",\"authVersion\":\"FIS_v2\",\"sdkVersion\":\"a:18.0.0\"}");
    // Refused: GmsCore is asked all the same, without the installation's authorization; its answer says why.
    if (installation != null) System.out.println("fcm : installation Firebase créée");

    // GmsRpc.setDefaultAttributesToBundle.
    Object packages = Reflect.call(application, "getPackageManager");
    Bundle request = new Bundle();
    request.putString("scope", "*");
    request.putString("sender", sender);
    request.putString("subtype", sender);
    request.putString("gmp_app_id", appId);
    request.putString("gmsv", "" + Reflect.get(Reflect.call(packages, "getPackageInfo", GMS, 0), "versionCode"));
    request.putString("osv", "" + android.os.Build.VERSION.SDK_INT);
    request.putString("app_ver", "1");
    request.putString("app_ver_name", "1.0");
    // The SHA-1 of the application's name in FirebaseApp, "[DEFAULT]".
    request.putString("firebase-app-name-hash", java.util.Base64.getUrlEncoder().withoutPadding().encodeToString(
        java.security.MessageDigest.getInstance("SHA-1").digest("[DEFAULT]".getBytes(StandardCharsets.UTF_8))));
    request.putString("appid", installation == null ? fid : installation.optString("fid"));
    if (installation != null) {
      request.putString("Goog-Firebase-Installations-Auth", installation.optJSONObject("authToken").optString("token"));
    }
    request.putString("cliv", "fcm-24.0.0");
    // On its first start the device has no identity yet, until GmsCore's checkin: AUTHENTICATION_FAILED.
    Bundle answer = ask(application, packageName, request);
    for (int i = 0; i < 12 && "AUTHENTICATION_FAILED".equals(answer.getString("error")); i++) {
      Thread.sleep(10000);
      answer = ask(application, packageName, request);
    }
    String token = answer.getString("registration_id");
    if (token == null) {
      System.out.println("fcm : jeton refusé, " + answer.getString("error"));
      ProcessLauncher.endFromProbe();
      return;
    }
    System.out.println("fcm : jeton " + token);
  }

  /** A POST of the Firebase API: its answer, or null once its error is printed. */
  private static JSONObject post(String url, String packageName, String key, String body) throws Exception {
    java.net.HttpURLConnection c = (java.net.HttpURLConnection) new java.net.URL(url).openConnection();
    c.setRequestMethod("POST");
    c.setDoOutput(true);
    c.setRequestProperty("Content-Type", "application/json");
    c.setRequestProperty("Accept", "application/json");
    c.setRequestProperty("X-Android-Package", packageName);
    c.setRequestProperty("x-goog-api-key", key);
    try (java.io.OutputStream out = c.getOutputStream()) {
      out.write(body.getBytes(StandardCharsets.UTF_8));
    }
    int code = c.getResponseCode();
    java.io.ByteArrayOutputStream read = new java.io.ByteArrayOutputStream();
    try (java.io.InputStream in = code < 400 ? c.getInputStream() : c.getErrorStream()) {
      byte[] buffer = new byte[4096];
      for (int n; (n = in.read(buffer)) > 0;) read.write(buffer, 0, n);
    }
    JSONObject answer = new JSONObject(new String(read.toByteArray(), StandardCharsets.UTF_8));
    if (code == 200) return answer;
    System.out.println("fcm : Firebase refuse (" + code + "), " + answer.optJSONObject("error").optString("message"));
    return null;
  }

  /** MessengerIpcClient.TwoWayRequest: one request to GmsCore's service, and its answer. */
  private static Bundle ask(Object application, String packageName, Bundle request) throws Exception {
    CompletableFuture<Bundle> answer = new CompletableFuture<>();
    Bundle data = new Bundle();
    data.putBoolean("oneWay", false);
    data.putString("pkg", packageName);
    data.putBundle("data", request);
    android.os.Messenger here = new android.os.Messenger(new android.os.Handler(android.os.Looper.getMainLooper()) {
      @Override
      public void handleMessage(android.os.Message m) {
        Bundle b = m.getData();
        if (b.getBoolean("unsupported", false)) {
          answer.completeExceptionally(new IllegalStateException("Not supported by GmsCore"));
        } else {
          answer.complete(b.getBundle("data") == null ? new Bundle() : b.getBundle("data"));
        }
      }
    });
    android.content.ServiceConnection connection = new android.content.ServiceConnection() {
      @Override
      public void onServiceConnected(android.content.ComponentName name, android.os.IBinder service) {
        android.os.Message m = new android.os.Message();
        m.what = 1;
        m.arg1 = 1;  // the request's number, given back
        m.replyTo = here;
        m.setData(data);
        Reflect.call(new android.os.Messenger(service), "send", m);
      }

      @Override
      public void onServiceDisconnected(android.content.ComponentName name) {
        answer.completeExceptionally(new IllegalStateException("Service disconnected"));
      }
    };
    android.content.Intent service = new android.content.Intent("com.google.android.c2dm.intent.REGISTER").setPackage(GMS);
    if (!(Boolean) Reflect.call(application, "bindService", service, connection, BIND_AUTO_CREATE)) {
      throw new IllegalStateException("GmsCore : service c2dm absent");
    }
    System.out.println("fcm : jeton demandé à GmsCore");
    try {
      return answer.get(120, TimeUnit.SECONDS);
    } finally {
      Reflect.call(application, "unbindService", connection);
    }
  }
}
