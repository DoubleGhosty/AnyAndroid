package aa.host;

import android.app.Activity;
import android.content.BroadcastReceiver;
import android.content.ComponentName;
import android.content.Context;
import android.content.Intent;
import android.graphics.Bitmap;
import android.net.Uri;
import java.io.File;
import java.io.FileOutputStream;
import java.io.InputStream;
import java.util.Collections;

/**
 * What the "Share" button of an application does (e2e process-share): Intent.createChooser, and the image's own sheet
 * (com.android.intentresolver) in front of it. share-demo shares a text, and installs share-target while the sheet is open: the
 * sheet must add it to its list. The user chooses it (the test's input), it prints what it was given and ends; share-demo then
 * shares a picture of its provider, which is not exported: the sheet, then the application chosen, read it by the grant.
 */
public final class ShareProbe {
  private ShareProbe() {}

  private static final String CHOSEN = "aa.host.SHARE_CHOSEN";
  static final String PICTURES = "content://com.anyandroid.samples.share.pictures/";
  private static final int RED = 0xFFCC0000, BLUE = 0xFF0000CC;

  static Activity sender;
  /** What to do next, each time the application is back in front; null before the probe runs. */
  static Runnable step;
  private static boolean only;
  private static int shared;
  /** The application the user chose, as the sheet tells the one that shares. */
  private static String chosen;

  public static Object run(Object app) throws Exception {
    BroadcastReceiver choice = new BroadcastReceiver() {
      @Override
      public void onReceive(Context context, Intent intent) {
        ComponentName component = intent.getParcelableExtra("android.intent.extra.CHOSEN_COMPONENT", ComponentName.class);
        chosen = component.getPackageName();
      }
    };
    Context.class.getMethod("registerReceiver", BroadcastReceiver.class, Class.forName("android.content.IntentFilter"), int.class)
        .invoke(app, choice, Reflect.newInstance(Class.forName("android.content.IntentFilter"), CHOSEN), 4 /* NOT_EXPORTED */);
    writePictures(app);
    step = ShareProbe::next;
    Reflect.call(sender, "runOnUiThread", step);
    new Thread(() -> {
      try {
        Thread.sleep(8000);  // the sheet is open, with the image's applications
        InstallProbe.install(app, Collections.singletonList(new File("/sdcard/share-target.apk")), null);
      } catch (Exception e) {
        System.out.println("partage : installation " + e);
      }
    }, "ShareProbe").start();
    return Boolean.FALSE;
  }

  /** The pictures of the provider (SharedPictures). */
  static void writePictures(Object app) throws Exception {
    File files = (File) Reflect.call(app, "getFilesDir");
    for (String name : new String[] {"image.png", "secret.png"}) {
      int[] pixels = new int[300 * 200];
      for (int i = 0; i < pixels.length; i++) pixels[i] = i % 300 < 150 ? RED : BLUE;
      try (FileOutputStream out = new FileOutputStream(new File(files, name))) {
        Bitmap.createBitmap(pixels, 300, 200, Bitmap.Config.ARGB_8888).compress(Bitmap.CompressFormat.PNG, 100, out);
      }
    }
  }

  /**
   * As most applications ask, on a device where one application takes a text: the sheet opens it at once (e2e process-share-only).
   */
  public static final class Only {
    private Only() {}

    public static Object run(Object app) {
      only = true;
      Reflect.call(sender, "runOnUiThread", (Runnable) ShareProbe::next);
      return Boolean.FALSE;
    }
  }

  /** MainActivity.onResume: at its start, then after each share. */
  public static void resumed(Activity activity) {
    sender = activity;
    if (step != null) step.run();
  }

  private static void next() {
    Intent send = new Intent("android.intent.action.SEND");
    switch (shared++) {
      case 0:
        Reflect.call(send, "setType", "text/plain");
        send.putExtra("android.intent.extra.TEXT", "Un texte à partager");
        break;
      case 1:
        Reflect.call(send, "setType", "image/png");
        Uri picture = Uri.parse(PICTURES + "image.png");
        Reflect.call(send, "putExtra", "android.intent.extra.STREAM", picture);
        // As ShareCompat does: what createChooser gives the sheet too, for its preview.
        Reflect.call(send, "setClipData", Reflect.callStatic(Reflect.type("android.content.ClipData"), "newRawUri", "", picture));
        send.addFlags(1);  // FLAG_GRANT_READ_URI_PERMISSION
        break;
      default:
        System.out.println("partage : fini, choisie " + chosen);
        ProcessLauncher.endFromProbe();
        return;
    }
    Intent told = new Intent(CHOSEN).setPackage("com.anyandroid.samples.share");
    Object pending = Reflect.callStatic(Reflect.type("android.app.PendingIntent"), "getBroadcast", sender, 0, told,
        0x0A000000 /* FLAG_MUTABLE | FLAG_UPDATE_CURRENT */);
    Intent sheet = (Intent) Reflect.callStatic(Intent.class, "createChooser", send, null, Reflect.call(pending, "getIntentSender"));
    if (!only) sheet.putExtra("android.intent.extra.AUTO_LAUNCH_SINGLE_CHOICE", false);
    System.out.println("partage : " + send.getType() + ", choisie " + chosen);
    chosen = null;
    Reflect.call(sender, "startActivity", sheet);
  }

  /** ReceiveActivity.onCreate, in the process of share-target. */
  public static void received(Activity activity) {
    Intent intent = activity.getIntent();
    if (JobUidProbe.ACTION.equals(intent.getAction())) {
      JobUidProbe.other(activity);
      return;
    }
    String text = intent.getStringExtra("android.intent.extra.TEXT");
    Uri picture = intent.getData() != null ? intent.getData() : intent.getParcelableExtra("android.intent.extra.STREAM", Uri.class);
    System.out.println("reçu : " + intent.getType() + (text == null ? "" : ", « " + text + " »")
        + (picture == null ? "" : ", image " + read(activity, picture)) + ", de " + Reflect.call(activity, "getReferrer")
        + ", la feuille " + (Reflect.call(activity, "getCallingActivity") == null ? "effacée" : "visible"));
    if (picture != null) System.out.println("reçu : une autre image " + read(activity, Uri.parse(PICTURES + "secret.png")));
  }

  private static String read(Activity activity, Uri uri) {
    try (InputStream in = (InputStream) Reflect.call(Reflect.call(activity, "getContentResolver"), "openInputStream", uri)) {
      Bitmap b = (Bitmap) Reflect.callStatic(Reflect.type("android.graphics.BitmapFactory"), "decodeStream", in);
      return b.getWidth() + " x " + b.getHeight() + (b.getPixel(10, 10) == RED && b.getPixel(290, 190) == BLUE ? " juste" : " fausse");
    } catch (Exception e) {
      Throwable t = e;
      while (t.getCause() != null) t = t.getCause();
      return "refusée : " + t.getClass().getSimpleName();
    }
  }
}
