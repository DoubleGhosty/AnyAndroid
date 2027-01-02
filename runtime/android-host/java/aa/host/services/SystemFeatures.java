package aa.host.services;

import android.content.pm.FeatureInfo;
import java.util.ArrayList;
import java.util.Arrays;
import java.util.Collections;
import java.util.List;

/**
 * The device features AnyAndroid provides (what SystemConfig reads from /etc/permissions on a
 * phone): only those it implements, so that applications do not take a camera or a GPS for
 * granted. The mouse stands in for a touch screen; Wi-Fi is there, turned off (WifiService).
 */
public final class SystemFeatures {
  private static final List<String> NAMES = names();

  // The WebView only with WebView2 (ADR-010): otherwise a device without WebView, whose
  // WebViewFactory refuses to make one.
  private static List<String> names() {
    List<String> names = new ArrayList<>(Arrays.asList(
        "android.hardware.faketouch",
        "android.hardware.screen.landscape",
        "android.hardware.screen.portrait",
        "android.hardware.touchscreen",
        "android.hardware.wifi",
        "android.software.app_widgets"));
    if (AudioPolicyService.hasMicrophone()) names.add("android.hardware.microphone");
    // As PackageManagerService has them from the HAL: "camera" is one that faces away from the user.
    if (aa.host.HostCamera.present()) {
      names.add("android.hardware.camera.any");
      names.add(aa.host.HostCamera.sensor().front ? "android.hardware.camera.front" : "android.hardware.camera");
    }
    if (aa.host.HostHello.exists()) names.add("android.software.secure_lock_screen");
    if (HostLocation.exists()) {
      names.add("android.hardware.location");
      names.add("android.hardware.location.gps");
      names.add("android.hardware.location.network");
    }
    for (int type : aa.host.SensorAccess.types()) {
      String sensor = type == 1 ? "accelerometer" : type == 2 ? "compass" : type == 4 ? "gyroscope" : type == 5 ? "light" : null;
      if (sensor != null) names.add("android.hardware.sensor." + sensor);
    }
    if (aa.host.webkit.WebViewHost.available()) names.add("android.software.webview");
    // The dialog is an application of its own, in a process of its own.
    if (aa.host.Processes.enabled() && new java.io.File("/system/app/PrintSpooler").isDirectory()) names.add("android.software.print");
    return Collections.unmodifiableList(names);
  }

  private SystemFeatures() {}

  public static boolean has(String name) {
    return NAMES.contains(name);
  }

  public static List<FeatureInfo> list() {
    List<FeatureInfo> out = new ArrayList<>();
    for (String n : NAMES) {
      FeatureInfo f = new FeatureInfo();
      f.name = n;
      out.add(f);
    }
    return out;
  }
}
