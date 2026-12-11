package aa.host.services;

import android.hardware.display.Time;
import android.os.Binder;

/**
 * The "color_display" service (ColorDisplayService) of a display without color management or
 * hardware color transforms (no SurfaceFlinger: getTransformCapabilities is
 * TRANSFORM_CAPABILITY_NONE): Night Light, white balance, Extra Dim and saturation keep their
 * state, with ColorDisplayService's defaults (Night Light off, 2850 K, no schedule, custom
 * times 22:00 to 06:00; Extra Dim off, strength 0), but nothing changes on screen. Changes need
 * CONTROL_DISPLAY_COLOR_TRANSFORMS (@EnforcePermission of IColorDisplayManager).
 */
public final class ColorDisplayService extends android.hardware.display.IColorDisplayManager.Stub {
  private static final String CONTROL = "android.permission.CONTROL_DISPLAY_COLOR_TRANSFORMS";

  private final PackageService packages;
  private boolean nightActivated;
  private int nightTemperature = 2850;  // config_nightDisplayColorTemperatureDefault
  private int nightAutoMode = 0;  // AUTO_MODE_DISABLED (config_defaultNightDisplayAutoMode)
  private Time customStart;
  private Time customEnd;
  private int colorMode = 0;  // COLOR_MODE_NATURAL
  private boolean whiteBalance;
  private boolean reduceBright;
  private int reduceBrightStrength;
  private int saturation = 100;

  public ColorDisplayService(PackageService packages) {
    super(LocalPermissionEnforcer.INSTANCE);
    this.packages = packages;
  }

  private void enforce() {
    int uid = Binder.getCallingUid();
    if (uid == 0 || uid == 1000 || packages.checkUidPermission(CONTROL, uid) == 0) return;
    throw new SecurityException("Access denied, requires: " + CONTROL);
  }

  private static Time time(int hour, int minute) {
    return new Time(java.time.LocalTime.of(hour, minute));
  }

  public boolean isDeviceColorManaged() {
    return false;
  }

  public synchronized boolean setSaturationLevel(int level) {
    enforce();
    if (level < 0 || level > 100) throw new IllegalArgumentException("Saturation level must be between 0 and 100");
    saturation = level;
    return true;
  }

  public boolean setAppSaturationLevel(String packageName, int level) {
    enforce();
    return false;
  }

  public synchronized boolean isSaturationActivated() {
    enforce();
    return saturation != 100;
  }

  public int getTransformCapabilities() {
    enforce();
    return 0;  // TRANSFORM_CAPABILITY_NONE
  }

  public synchronized boolean isNightDisplayActivated() {
    return nightActivated;
  }

  public synchronized boolean setNightDisplayActivated(boolean activated) {
    enforce();
    nightActivated = activated;
    return true;
  }

  public synchronized int getNightDisplayColorTemperature() {
    return nightTemperature;
  }

  public synchronized boolean setNightDisplayColorTemperature(int temperature) {
    enforce();
    nightTemperature = temperature;
    return true;
  }

  public synchronized int getNightDisplayAutoMode() {
    enforce();
    return nightAutoMode;
  }

  public synchronized int getNightDisplayAutoModeRaw() {
    return nightAutoMode;
  }

  public synchronized boolean setNightDisplayAutoMode(int autoMode) {
    enforce();
    if (autoMode < 0 || autoMode > 2) throw new IllegalArgumentException("Invalid autoMode: " + autoMode);
    nightAutoMode = autoMode;
    return true;
  }

  public synchronized Time getNightDisplayCustomStartTime() {
    if (customStart == null) customStart = time(22, 0);
    return customStart;
  }

  public synchronized boolean setNightDisplayCustomStartTime(Time time) {
    enforce();
    customStart = time;
    return true;
  }

  public synchronized Time getNightDisplayCustomEndTime() {
    if (customEnd == null) customEnd = time(6, 0);
    return customEnd;
  }

  public synchronized boolean setNightDisplayCustomEndTime(Time time) {
    enforce();
    customEnd = time;
    return true;
  }

  public synchronized int getColorMode() {
    return colorMode;
  }

  public synchronized void setColorMode(int mode) {
    enforce();
    colorMode = mode;
  }

  public synchronized boolean isDisplayWhiteBalanceEnabled() {
    return whiteBalance;
  }

  public synchronized boolean setDisplayWhiteBalanceEnabled(boolean enabled) {
    enforce();
    whiteBalance = enabled;
    return true;
  }

  public synchronized boolean isReduceBrightColorsActivated() {
    return reduceBright;
  }

  public synchronized boolean setReduceBrightColorsActivated(boolean activated) {
    enforce();
    reduceBright = activated;
    return true;
  }

  public synchronized int getReduceBrightColorsStrength() {
    return reduceBrightStrength;
  }

  public synchronized boolean setReduceBrightColorsStrength(int strength) {
    enforce();
    reduceBrightStrength = strength;
    return true;
  }

  public float getReduceBrightColorsOffsetFactor() {
    return 0f;
  }
}
