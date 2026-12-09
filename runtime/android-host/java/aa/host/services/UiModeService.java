package aa.host.services;

import android.app.IUiModeManagerCallback;

/**
 * The "uimode" service: UiModeManagerService (android-17.0.0_r1) with the resources' defaults
 * of the image (config_defaultNightMode: no night mode; config_lockUiMode and
 * config_lockDayNightMode false): a normal device, never in car, desk, television or night mode,
 * as the configuration given to applications says (DisplayService). Night mode changes are not
 * applied to the configuration yet.
 */
public final class UiModeService extends android.app.IUiModeManager.Stub {
  /** Configuration.UI_MODE_TYPE_NORMAL; UiModeManager.MODE_NIGHT_NO, MODE_NIGHT_CUSTOM_TYPE_UNKNOWN. */
  private static final int UI_MODE_TYPE_NORMAL = 1;
  private static final int MODE_NIGHT_NO = 1;
  private static final int MODE_NIGHT_CUSTOM_TYPE_UNKNOWN = -1;

  public UiModeService() {
    super(LocalPermissionEnforcer.INSTANCE);
  }

  public int getCurrentModeType(int userId) {
    return UI_MODE_TYPE_NORMAL;
  }

  public int getNightMode(int userId) {
    return MODE_NIGHT_NO;
  }

  public int getNightModeCustomType() {
    return MODE_NIGHT_CUSTOM_TYPE_UNKNOWN;
  }

  public boolean isUiModeLocked() {
    return false;
  }

  public boolean isNightModeLocked() {
    return false;
  }

  /** UiModeManager.ContrastUtils.CONTRAST_DEFAULT_VALUE. */
  public float getContrast(int userId) {
    return 0f;
  }

  /** UiModeManager.FORCE_INVERT_TYPE_OFF: the force-dark inversion is off by default. */
  public int getForceInvertState(int userId) {
    return 0;
  }

  /** No mode ever changes: the callbacks are never called. */
  public void addCallback(IUiModeManagerCallback callback, int userId) {}

  public void removeCallback(IUiModeManagerCallback callback, int userId) {}
}
