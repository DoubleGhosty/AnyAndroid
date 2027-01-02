package aa.host.services;

import aa.host.HostHello;
import aa.host.HostPrinters;
import aa.host.HostRecognizers;
import aa.host.HostVoices;
import java.io.File;
import java.util.ArrayList;
import java.util.List;
import java.util.function.BooleanSupplier;

/**
 * The system applications that come with the host instead of the system image (apps/), for what Windows does in their place. A
 * device has one when the PC has what it needs as it starts, and a process for it.
 */
final class HostApps {
  static final class App {
    final String name, apk;
    /** Depends neither on the image nor on the applications installed. */
    final int uid;
    /** As PackageService's index has it: the actions of its activities, then of its services. */
    final String line;
    private final BooleanSupplier useful;

    /** `directory`: where the CLI mounts it (kHostApps). */
    App(String name, int uid, String directory, String activityActions, String serviceActions, BooleanSupplier useful) {
      this.name = name;
      this.uid = uid;
      this.apk = "/vendor/app/" + directory + "/" + directory + ".apk";
      this.line = name + "\t" + apk + "\t\t" + activityActions + "\t" + serviceActions + "\t\t";
      this.useful = useful;
    }
  }

  /** In place of the activity of Settings, which every application sees (config_forceQueryablePackages). */
  private static final String CREDENTIAL = "com.anyandroid.credential";

  /** Seen by every application, whatever its manifest says. */
  static boolean queryable(String packageName) {
    return CREDENTIAL.equals(packageName);
  }

  private static final App[] ALL = {
      new App("com.anyandroid.tts", 19990, "SpeechEngine", "android.speech.tts.engine.CHECK_TTS_DATA",
          "android.intent.action.TTS_SERVICE", () -> HostVoices.list().length > 0),
      new App("com.anyandroid.print", 19991, "Printers", "", "android.printservice.PrintService",
          () -> HostPrinters.list().length > 0),
      new App("com.anyandroid.stt", 19992, "SpeechRecognition", "android.speech.action.RECOGNIZE_SPEECH",
          "android.speech.RecognitionService", () -> HostRecognizers.list().length > 0),
      new App(CREDENTIAL, 19993, "ScreenLock", "android.app.action.CONFIRM_DEVICE_CREDENTIAL", "", HostHello::exists),
  };

  private HostApps() {}

  /** Those this device has, beside the packages of its image (the lines of its index). */
  static List<App> present(String[] image) {
    List<App> out = new ArrayList<>();
    if (!aa.host.Processes.enabled()) return out;
    for (App app : ALL) if (!has(image, app.name) && new File(app.apk).isFile() && app.useful.getAsBoolean()) out.add(app);
    return out;
  }

  private static boolean has(String[] image, String name) {
    for (String line : image) if (line.startsWith(name + "\t")) return true;
    return false;
  }

  /** That one, by its package or by its APK, whether the device has it or not; null for another. */
  static App of(String nameOrApk) {
    for (App app : ALL) if (app.name.equals(nameOrApk) || app.apk.equals(nameOrApk)) return app;
    return null;
  }

  static App ofUid(int uid) {
    for (App app : ALL) if (app.uid == uid) return app;
    return null;
  }
}
