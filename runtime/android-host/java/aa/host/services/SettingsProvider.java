package aa.host.services;

import android.content.ComponentName;
import android.content.ContentProvider;
import android.content.ContentValues;
import android.content.Intent;
import android.content.pm.ResolveInfo;
import android.content.pm.ServiceInfo;
import android.database.Cursor;
import android.net.Uri;
import android.os.Bundle;
import java.io.DataInputStream;
import java.io.File;
import java.io.FileInputStream;
import java.io.FileOutputStream;
import java.io.IOException;
import java.io.InputStream;
import java.io.OutputStream;
import java.util.HashMap;
import java.util.Map;
import java.util.Properties;

/**
 * The "settings" content provider (ADR-006 J3-J4): Settings.Global, Secure, System and the
 * DeviceConfig flags (Config), through the call() protocol of the platform's SettingsProvider
 * (GET_, PUT_, DELETE_ and LIST_config). Values not set read as null, so the framework's
 * defaults apply. Each table persists in /data/system/settings_<table>.properties. ANDROID_ID
 * (Settings.Secure "android_id") is 64 random bits drawn on first use, as the per-application
 * SSAID of Android 8+, never derived from the host. There is no generation tracking (callers
 * then read again each time).
 */
public final class SettingsProvider extends ContentProvider {
  /** Settings.AUTHORITY. */
  public static final String AUTHORITY = "settings";

  private static final String DIR = "/data/system";

  private final Map<String, Map<String, String>> tables = new HashMap<>();

  public SettingsProvider() {
    for (String table : new String[] {"global", "secure", "system", "config"}) tables.put(table, load(table));
    // A device past its setup wizard, as an application expects to find it.
    tables.get("global").putIfAbsent("device_provisioned", "1");
    tables.get("secure").putIfAbsent("user_setup_complete", "1");
    tables.get("system").putIfAbsent("font_scale", "1.0");
    // PowerManagerService.incrementBootCount: a start of system_server is a boot.
    String boots = tables.get("global").get("boot_count");
    tables.get("global").put("boot_count", boots == null ? "1" : String.valueOf(Integer.parseInt(boots) + 1));
    save("global");
  }

  /** Settings.Secure.VOICE_RECOGNITION_SERVICE. */
  private static final String RECOGNIZER = "voice_recognition_service";

  ComponentName recognizer() {
    String name;
    synchronized (tables) {
      name = tables.get("secure").get(RECOGNIZER);
    }
    return name == null ? null : ComponentName.unflattenFromString(name);
  }

  /**
   * The recognizer of applications that name none (VoiceInteractionManagerService.initForUser): the one of the setting while
   * it exists, otherwise the first of the system.
   */
  void chooseRecognizer(PackageService packages) {
    ComponentName chosen = recognizer();
    if (chosen != null && packages.getServiceInfo(chosen, 0, 0) != null) return;
    for (Object found : packages.queryIntentServices(new Intent("android.speech.RecognitionService"), null, 0, 0).getList()) {
      ServiceInfo info = ((ResolveInfo) found).serviceInfo;
      if ((info.applicationInfo.flags & 1) == 0) continue;  // FLAG_SYSTEM
      synchronized (tables) {
        tables.get("secure").put(RECOGNIZER, new ComponentName(info.packageName, info.name).flattenToShortString());
        save("secure");
      }
      return;
    }
  }

  /**
   * SettingsProvider.openFile of android-17.0.0_r1: only the ringtone caches of
   * Settings.System (ringtone_cache, ringtone_cache_*, notification_sound_cache,
   * alarm_alert_cache) are files; anything else is refused. AnyAndroid has no media provider,
   * so no ringtone is ever cached: the cache file does not exist and opening it fails as
   * ParcelFileDescriptor.open does.
   */
  @Override
  public android.os.ParcelFileDescriptor openFile(Uri uri, String mode) throws java.io.FileNotFoundException {
    // Settings.System.RINGTONE_CACHE_URI, NOTIFICATION_SOUND_CACHE_URI, ALARM_ALERT_CACHE_URI,
    // and content://settings/<any>/ringtone_cache<suffix> for a PhoneAccountHandle.
    java.util.List<String> segments = uri.getPathSegments();
    boolean settings = "content".equals(uri.getScheme()) && AUTHORITY.equals(uri.getAuthority());
    String name = settings && segments.size() == 2 ? segments.get(1) : null;
    boolean system = name != null && "system".equals(segments.get(0));
    boolean cache = name != null && (name.startsWith("ringtone_cache")
        || (system && (name.equals("notification_sound_cache") || name.equals("alarm_alert_cache"))));
    if (!cache) {
      throw new java.io.FileNotFoundException("Direct file access no longer supported; "
          + "ringtone playback is available through android.media.Ringtone");
    }
    File file = new File("/data/system_de/0/ringtones", name);
    throw new java.io.FileNotFoundException(file + ": open failed: ENOENT (No such file or directory)");
  }

  private static File file(String table) {
    return new File(DIR, "settings_" + table + ".properties");
  }

  private static Map<String, String> load(String table) {
    Map<String, String> values = new HashMap<>();
    File f = file(table);
    if (!f.exists()) return values;
    Properties p = new Properties();
    try (InputStream in = new FileInputStream(f)) {
      p.load(in);
    } catch (IOException e) {
      return values;  // unreadable: the defaults
    }
    for (String name : p.stringPropertyNames()) values.put(name, p.getProperty(name));
    return values;
  }

  /** Writes a table (a null value is not stored: it reads as null anyway). */
  private void save(String table) {
    Properties p = new Properties();
    for (Map.Entry<String, String> e : tables.get(table).entrySet()) {
      if (e.getValue() != null) p.setProperty(e.getKey(), e.getValue());
    }
    try (OutputStream out = new FileOutputStream(file(table))) {
      p.store(out, null);
    } catch (IOException e) {
      // No persistence (no /data/system): the values stay in memory.
    }
  }

  /**
   * The defaults the platform's SettingsProvider writes when it creates its tables
   * (DatabaseHelper.loadSystemSettings, loadSecureSettings, loadGlobalSettings at
   * android-17.0.0_r1): table, Settings class, constant, kind, resource of the image's
   * SettingsProvider.apk ("android:" for the framework's) or literal value, fraction base.
   * Generated from DatabaseHelper.java, then the defaults SettingsProvider.UpgradeController's
   * upgrade steps add (a string default only when not empty, as they insert it).
   */
  private static final String[][] DEFAULTS = {
      {"system", "System", "HAPTIC_FEEDBACK_ENABLED", "BOOLEAN", "def_haptic_feedback", "0"},
      {"system", "System", "DTMF_TONE_WHEN_DIALING", "BOOLEAN", "def_dtmf_tones_enabled", "0"},
      {"system", "System", "SOUND_EFFECTS_ENABLED", "BOOLEAN", "def_sound_effects_enabled", "0"},
      {"system", "System", "LOCKSCREEN_SOUNDS_ENABLED", "INTEGER", "def_lockscreen_sounds_enabled", "0"},
      {"system", "System", "DIM_SCREEN", "BOOLEAN", "def_dim_screen", "0"},
      {"system", "System", "SCREEN_OFF_TIMEOUT", "INTEGER", "def_screen_off_timeout", "0"},
      {"system", "System", "DTMF_TONE_TYPE_WHEN_DIALING", "LITERAL", "0", "0"},
      {"system", "System", "HEARING_AID_COMPATIBILITY", "LITERAL", "0", "0"},
      {"system", "System", "TTY_MODE", "LITERAL", "0", "0"},
      {"system", "System", "SCREEN_BRIGHTNESS", "INTEGER", "def_screen_brightness", "0"},
      {"system", "System", "SCREEN_BRIGHTNESS_MODE", "BOOLEAN", "def_screen_brightness_automatic_mode", "0"},
      {"system", "System", "ACCELEROMETER_ROTATION", "BOOLEAN", "def_accelerometer_rotation", "0"},
      {"system", "System", "USER_ROTATION", "INTEGER", "def_user_rotation", "0"},
      {"system", "System", "NOTIFICATION_LIGHT_PULSE", "BOOLEAN", "def_notification_pulse", "0"},
      {"system", "System", "POINTER_SPEED", "INTEGER", "def_pointer_speed", "0"},
      {"secure", "Secure", "BACKUP_ENABLED", "BOOLEAN", "def_backup_enabled", "0"},
      {"secure", "Secure", "BACKUP_TRANSPORT", "STRING", "def_backup_transport", "0"},
      {"secure", "Secure", "ADB_ENABLED", "LITERAL", "0", "0"},
      {"secure", "Secure", "ALLOW_MOCK_LOCATION", "MOCK", null, "0"},
      {"secure", "Secure", "MOUNT_PLAY_NOTIFICATION_SND", "BOOLEAN", "def_mount_play_notification_snd", "0"},
      {"secure", "Secure", "MOUNT_UMS_AUTOSTART", "BOOLEAN", "def_mount_ums_autostart", "0"},
      {"secure", "Secure", "MOUNT_UMS_PROMPT", "BOOLEAN", "def_mount_ums_prompt", "0"},
      {"secure", "Secure", "MOUNT_UMS_NOTIFY_ENABLED", "BOOLEAN", "def_mount_ums_notify_enabled", "0"},
      {"secure", "Secure", "LONG_PRESS_TIMEOUT", "INTEGER", "def_long_press_timeout_millis", "0"},
      {"secure", "Secure", "TOUCH_EXPLORATION_ENABLED", "BOOLEAN", "def_touch_exploration_enabled", "0"},
      {"secure", "Secure", "ACCESSIBILITY_SPEAK_PASSWORD", "BOOLEAN", "def_accessibility_speak_password", "0"},
      {"secure", "System", "LOCKSCREEN_DISABLED", "LITERAL", "1", "0"},
      {"secure", "Secure", "ACCESSIBILITY_DISPLAY_MAGNIFICATION_ENABLED", "BOOLEAN", "def_accessibility_display_magnification_enabled", "0"},
      {"secure", "Secure", "ACCESSIBILITY_DISPLAY_MAGNIFICATION_SCALE", "FRACTION", "def_accessibility_display_magnification_scale", "1"},
      {"secure", "Secure", "USER_SETUP_COMPLETE", "BOOLEAN", "def_user_setup_complete", "0"},
      {"secure", "Secure", "IMMERSIVE_MODE_CONFIRMATIONS", "STRING", "def_immersive_mode_confirmations", "0"},
      {"secure", "Secure", "INSTALL_NON_MARKET_APPS", "BOOLEAN", "def_install_non_market_apps", "0"},
      {"secure", "Secure", "WAKE_GESTURE_ENABLED", "BOOLEAN", "def_wake_gesture_enabled", "0"},
      {"secure", "Secure", "LOCK_SCREEN_SHOW_NOTIFICATIONS", "INTEGER", "def_lock_screen_show_notifications", "0"},
      {"secure", "Secure", "LOCK_SCREEN_ALLOW_PRIVATE_NOTIFICATIONS", "BOOLEAN", "def_lock_screen_allow_private_notifications", "0"},
      {"secure", "Secure", "SLEEP_TIMEOUT", "INTEGER", "def_sleep_timeout", "0"},
      {"global", "System", "WINDOW_ANIMATION_SCALE", "FRACTION", "def_window_animation_scale", "1"},
      {"global", "System", "TRANSITION_ANIMATION_SCALE", "FRACTION", "def_window_transition_scale", "1"},
      {"global", "Global", "AIRPLANE_MODE_ON", "BOOLEAN", "def_airplane_mode_on", "0"},
      {"global", "Global", "THEATER_MODE_ON", "BOOLEAN", "def_theater_mode_on", "0"},
      {"global", "Global", "AIRPLANE_MODE_RADIOS", "STRING", "def_airplane_mode_radios", "0"},
      {"global", "Global", "SATELLITE_MODE_RADIOS", "STRING", "def_satellite_mode_radios", "0"},
      {"global", "Global", "SATELLITE_MODE_ENABLED", "INTEGER", "def_satellite_mode_enabled", "0"},
      {"global", "Global", "AIRPLANE_MODE_TOGGLEABLE_RADIOS", "STRING", "airplane_mode_toggleable_radios", "0"},
      {"global", "Global", "ASSISTED_GPS_ENABLED", "BOOLEAN", "assisted_gps_enabled", "0"},
      {"global", "Global", "AUTO_TIME", "BOOLEAN", "def_auto_time", "0"},
      {"global", "Global", "AUTO_TIME_ZONE", "BOOLEAN", "def_auto_time_zone", "0"},
      {"global", "Global", "STAY_ON_WHILE_PLUGGED_IN", "STAY_ON", null, "0"},
      {"global", "Global", "WIFI_SLEEP_POLICY", "INTEGER", "def_wifi_sleep_policy", "0"},
      {"global", "Global", "MODE_RINGER", "LITERAL", "2", "0"},
      {"global", "Global", "WIFI_ON", "BOOLEAN", "def_wifi_on", "0"},
      {"global", "Global", "WIFI_NETWORKS_AVAILABLE_NOTIFICATION_ON", "BOOLEAN", "def_networks_available_notification_on", "0"},
      {"global", "Global", "BLUETOOTH_ON", "BOOLEAN", "def_bluetooth_on", "0"},
      {"global", "Global", "CELL_ON", "INTEGER", "def_cell_on", "0"},
      {"global", "Global", "CDMA_CELL_BROADCAST_SMS", "LITERAL", "1", "0"},
      {"global", "Global", "DATA_ROAMING", "LITERAL", "0", "0"},
      {"global", "Global", "DEVICE_PROVISIONED", "BOOLEAN", "def_device_provisioned", "0"},
      {"global", "Global", "MOBILE_DATA", "LITERAL", "1", "0"},
      {"global", "Global", "NETSTATS_ENABLED", "BOOLEAN", "def_netstats_enabled", "0"},
      {"global", "Global", "USB_MASS_STORAGE_ENABLED", "BOOLEAN", "def_usb_mass_storage_enabled", "0"},
      {"global", "Global", "WIFI_MAX_DHCP_RETRY_COUNT", "INTEGER", "def_max_dhcp_retries", "0"},
      {"global", "Global", "WIFI_DISPLAY_ON", "BOOLEAN", "def_wifi_display_on", "0"},
      {"global", "Global", "LOCK_SOUND", "STRING", "def_lock_sound", "0"},
      {"global", "Global", "UNLOCK_SOUND", "STRING", "def_unlock_sound", "0"},
      {"global", "Global", "TRUSTED_SOUND", "STRING", "def_trusted_sound", "0"},
      {"global", "Global", "POWER_SOUNDS_ENABLED", "INTEGER", "def_power_sounds_enabled", "0"},
      {"global", "Global", "LOW_BATTERY_SOUND", "STRING", "def_low_battery_sound", "0"},
      {"global", "Global", "DOCK_SOUNDS_ENABLED", "INTEGER", "def_dock_sounds_enabled", "0"},
      {"global", "Global", "DOCK_SOUNDS_ENABLED_WHEN_ACCESSIBILITY", "INTEGER", "def_dock_sounds_enabled_when_accessibility", "0"},
      {"global", "Global", "DESK_DOCK_SOUND", "STRING", "def_desk_dock_sound", "0"},
      {"global", "Global", "DESK_UNDOCK_SOUND", "STRING", "def_desk_undock_sound", "0"},
      {"global", "Global", "CAR_DOCK_SOUND", "STRING", "def_car_dock_sound", "0"},
      {"global", "Global", "CAR_UNDOCK_SOUND", "STRING", "def_car_undock_sound", "0"},
      {"global", "Global", "DOCK_AUDIO_MEDIA_ENABLED", "INTEGER", "def_dock_audio_media_enabled", "0"},
      {"global", "Global", "SET_INSTALL_LOCATION", "LITERAL", "0", "0"},
      {"global", "Global", "DEFAULT_INSTALL_LOCATION", "LITERAL", "0", "0"},
      {"global", "Global", "EMERGENCY_TONE", "LITERAL", "0", "0"},
      {"global", "Global", "CALL_AUTO_RETRY", "LITERAL", "0", "0"},
      {"global", "Global", "LOW_BATTERY_SOUND_TIMEOUT", "INTEGER", "def_low_battery_sound_timeout", "0"},
      {"global", "Global", "WIFI_SCAN_ALWAYS_AVAILABLE", "INTEGER", "def_wifi_scan_always_available", "0"},
      {"global", "Global", "HEADS_UP_NOTIFICATIONS_ENABLED", "INTEGER", "def_heads_up_enabled", "0"},
      {"global", "Global", "DEVICE_NAME", "DEVICE_NAME", null, "0"},
      {"secure", "Secure", "SCREENSAVER_ENABLED", "BOOLEAN", "android:config_dreamsEnabledByDefault", "0"},
      {"secure", "Secure", "SCREENSAVER_ACTIVATE_ON_DOCK", "BOOLEAN", "android:config_dreamsActivatedOnDockByDefault", "0"},
      {"secure", "Secure", "SCREENSAVER_ACTIVATE_ON_SLEEP", "BOOLEAN", "android:config_dreamsActivatedOnSleepByDefault", "0"},
      {"secure", "Secure", "SCREENSAVER_DEFAULT_COMPONENT", "STRING", "android:config_dreamsDefaultComponent", "0"},
      // UpgradeController.onUpgradeLocked: the defaults its upgrade steps add (not the watches' ones,
      // nor LOCATION_MODE from LOCATION_PROVIDERS_ALLOWED: a new device has no such value to carry over).
      {"secure", "Secure", "LOCATION_MODE", "INTEGER", "def_location_mode", "0"},
      {"secure", "Secure", "DOUBLE_TAP_TO_WAKE", "BOOLEAN", "def_double_tap_to_wake", "0"},
      {"secure", "Secure", "NFC_PAYMENT_DEFAULT_COMPONENT", "STRING_NONEMPTY", "def_nfc_payment_component", "0"},
      {"global", "Global", "ADD_USERS_WHEN_LOCKED", "BOOLEAN", "def_add_users_from_lockscreen", "0"},
      {"global", "Global", "BLUETOOTH_DISABLED_PROFILES", "STRING_NONEMPTY", "def_bluetooth_disabled_profiles", "0"},
      {"secure", "Secure", "SHOW_IME_WITH_HARD_KEYBOARD", "BOOLEAN", "def_show_ime_with_hard_keyboard", "0"},
      {"secure", "Secure", "LONG_PRESS_TIMEOUT", "INTEGER", "def_long_press_timeout_millis", "0"},
      {"secure", "Secure", "MULTI_PRESS_TIMEOUT", "INTEGER", "def_multi_press_timeout_millis", "0"},
      {"secure", "Secure", "SYNC_PARENT_SOUNDS", "BOOLEAN", "def_sync_parent_sounds", "0"},
      {"system", "System", "END_BUTTON_BEHAVIOR", "INTEGER", "def_end_button_behavior", "0"},
      {"global", "Global", "WIFI_WAKEUP_ENABLED", "BOOLEAN", "def_wifi_wakeup_enabled", "0"},
      {"global", "Global", "DEFAULT_RESTRICT_BACKGROUND_DATA", "BOOLEAN", "def_restrict_background_data", "0"},
      {"secure", "Secure", "BACKUP_MANAGER_CONSTANTS", "STRING_NONEMPTY", "def_backup_manager_constants", "0"},
      {"global", "Global", "MOBILE_DATA_ALWAYS_ON", "BOOLEAN", "def_mobile_data_always_on", "0"},
      {"secure", "Secure", "BACKUP_LOCAL_TRANSPORT_PARAMETERS", "STRING_NONEMPTY", "def_backup_local_transport_parameters", "0"},
      {"secure", "Secure", "ZEN_DURATION", "INTEGER", "def_zen_duration", "0"},
      {"global", "Global", "BACKUP_AGENT_TIMEOUT_PARAMETERS", "STRING_NONEMPTY", "def_backup_agent_timeout_parameters", "0"},
      {"global", "Global", "SOUND_TRIGGER_DETECTION_SERVICE_OP_TIMEOUT", "INTEGER", "def_sound_trigger_detection_service_op_timeout", "0"},
      {"system", "System", "VIBRATE_WHEN_RINGING", "BOOLEAN", "def_vibrate_when_ringing", "0"},
      {"secure", "Secure", "CHARGING_SOUNDS_ENABLED", "BOOLEAN", "def_charging_sounds_enabled", "0"},
      {"secure", "Secure", "CHARGING_VIBRATION_ENABLED", "BOOLEAN", "def_charging_vibration_enabled", "0"},
      {"secure", "Secure", "AWARE_ENABLED", "BOOLEAN", "def_aware_enabled", "0"},
      {"secure", "Secure", "SKIP_GESTURE", "BOOLEAN", "def_skip_gesture", "0"},
      {"secure", "Secure", "SILENCE_GESTURE", "BOOLEAN", "def_silence_gesture", "0"},
      {"secure", "Secure", "AWARE_LOCK_ENABLED", "BOOLEAN", "def_aware_lock_enabled", "0"},
      {"global", "Global", "WIRELESS_CHARGING_STARTED_SOUND", "STRING_NONEMPTY", "def_wireless_charging_started_sound", "0"},
      {"global", "Global", "CHARGING_STARTED_SOUND", "STRING_NONEMPTY", "def_charging_started_sound", "0"},
      {"secure", "Secure", "ACCESSIBILITY_MAGNIFICATION_CAPABILITY", "INTEGER", "def_accessibility_magnification_capabilities", "0"},
      {"secure", "Secure", "SWIPE_BOTTOM_TO_NOTIFICATION_ENABLED", "BOOLEAN", "def_swipe_bottom_to_notification_enabled", "0"},
      {"secure", "Secure", "ONE_HANDED_MODE_ENABLED", "BOOLEAN", "def_one_handed_mode_enabled", "0"},
      {"global", "Global", "DEVELOPMENT_ENABLE_NON_RESIZABLE_MULTI_WINDOW", "BOOLEAN", "def_enable_non_resizable_multi_window", "0"},
      {"secure", "Secure", "ACCESSIBILITY_BUTTON_MODE", "INTEGER", "def_accessibility_button_mode", "0"},
      {"secure", "Secure", "ONE_HANDED_MODE_ACTIVATED", "BOOLEAN", "def_one_handed_mode_activated", "0"},
      {"secure", "Secure", "LOCK_SCREEN_SHOW_QR_CODE_SCANNER", "BOOLEAN", "def_lock_screen_show_qr_code_scanner", "0"},
      {"system", "System", "APPLY_RAMPING_RINGER", "BOOLEAN", "def_apply_ramping_ringer", "0"},
      {"global", "Global", "AIRPLANE_MODE_RADIOS", "STRING_NONEMPTY", "def_airplane_mode_radios", "0"},
      {"secure", "Secure", "STATUS_BAR_SHOW_VIBRATE_ICON", "INTEGER", "def_statusBarVibrateIconEnabled", "0"},
      {"secure", "Secure", "LOCK_SCREEN_SHOW_ONLY_UNSEEN_NOTIFICATIONS", "BOOLEAN", "def_lock_screen_show_only_unseen_notifications", "0"},
      {"global", "Global", "WIFI_ALWAYS_REQUESTED", "BOOLEAN", "def_enable_wifi_always_requested", "0"},
      {"global", "Global", "BATTERY_CHARGING_STATE_UPDATE_DELAY", "INTEGER", "def_battery_charging_state_update_delay_ms", "0"},
      {"global", "Global", "BATTERY_CHARGING_STATE_ENFORCE_LEVEL", "INTEGER", "def_battery_charging_state_enforce_level", "0"},
      {"secure", "Secure", "DOUBLE_TAP_TO_SLEEP", "BOOLEAN", "def_double_tap_to_sleep", "0"},
      {"system", "System", "TEXT_SHOW_PASSWORD", "BOOLEAN", "def_text_show_password", "0"},
  };

  private boolean defaultsLoaded;

  /** Seeds the defaults once the provider has its context: values already set are kept. */
  private synchronized void loadDefaults() {
    if (defaultsLoaded) return;
    Object context = aa.host.Reflect.call(this, "getContext");
    if (context == null) return;
    defaultsLoaded = true;
    Object own;
    try {
      Object pm = aa.host.Reflect.call(context, "getPackageManager");
      own = pm.getClass().getMethod("getResourcesForApplication", String.class).invoke(pm, "com.android.providers.settings");
    } catch (ReflectiveOperationException | RuntimeException e) {
      System.err.println("W/SettingsProvider: [AnyAndroid] ressources de SettingsProvider illisibles : " + e);
      return;
    }
    Object system = aa.host.Reflect.callStatic(aa.host.Reflect.type("android.content.res.Resources"), "getSystem");
    for (String[] d : DEFAULTS) {
      String key;
      try {
        key = (String) Class.forName("android.provider.Settings$" + d[1]).getField(d[2]).get(null);
      } catch (ReflectiveOperationException e) {
        continue;  // a constant this framework no longer has
      }
      String value;
      try {
        value = defaultValue(d, own, system);
      } catch (RuntimeException e) {
        Throwable cause = e.getCause() != null ? e.getCause() : e;
        // A default of @null (def_text_show_password of the GSI): no default, as
        // UpgradeController catches Resources.NotFoundException.
        if (cause.getClass().getName().equals("android.content.res.Resources$NotFoundException")) continue;
        System.err.println("W/SettingsProvider: [AnyAndroid] valeur par défaut de " + key + " illisible (" + d[4] + ") : " + cause);
        continue;
      }
      if (value != null) tables.get(d[0]).putIfAbsent(key, value);
    }
  }

  private static int resId(Object res, String name, String type, String pkg) {
    return (Integer) aa.host.Reflect.call(res, "getIdentifier", name, type, pkg);
  }

  private static String defaultValue(String[] d, Object own, Object system) {
    String settings = "com.android.providers.settings";
    switch (d[3]) {
      case "LITERAL": return d[4];
      case "MOCK": {
        Object v = aa.host.Reflect.callStatic(aa.host.Reflect.type("android.os.SystemProperties"), "get", "ro.allow.mock.location");
        return "1".equals(v) ? "1" : "0";
      }
      case "STAY_ON": {  // BatteryManager.BATTERY_PLUGGED_ANY when def_stay_on_while_plugged_in
        int id = resId(own, "def_stay_on_while_plugged_in", "bool", settings);
        return id != 0 && (Boolean) aa.host.Reflect.call(own, "getBoolean", id) ? "15" : "0";
      }
      case "DEVICE_NAME": {  // getDefaultDeviceName: def_device_name_simple with Build.MODEL
        int id = resId(own, "def_device_name_simple", "string", settings);
        if (id == 0) return null;
        String model = (String) aa.host.Reflect.getStatic(aa.host.Reflect.type("android.os.Build"), "MODEL");
        return (String) aa.host.Reflect.call(own, "getString", id, new Object[] {model});
      }
      default: break;
    }
    boolean framework = d[4].startsWith("android:");
    Object res = framework ? system : own;
    String name = framework ? d[4].substring(8) : d[4];
    boolean nonEmpty = d[3].equals("STRING_NONEMPTY");
    String kind = nonEmpty ? "STRING" : d[3];
    String type = kind.equals("BOOLEAN") ? "bool" : kind.equals("INTEGER") ? "integer" : kind.equals("STRING") ? "string" : "fraction";
    int id = resId(res, name, type, framework ? "android" : settings);
    if (id == 0) return null;
    switch (kind) {
      case "BOOLEAN": return (Boolean) aa.host.Reflect.call(res, "getBoolean", id) ? "1" : "0";
      case "INTEGER": return Integer.toString((Integer) aa.host.Reflect.call(res, "getInteger", id));
      case "STRING": {
        String v = (String) aa.host.Reflect.call(res, "getString", id);
        return nonEmpty && (v == null || v.isEmpty()) ? null : v;
      }
      default: {
        int base = Integer.parseInt(d[5]);
        return Float.toString((Float) aa.host.Reflect.call(res, "getFraction", id, base, base));
      }
    }
  }

  /** Settings.Secure.ANDROID_ID: 16 lowercase hexadecimal digits, drawn once. */
  private String androidId() {
    Map<String, String> secure = tables.get("secure");
    String id = secure.get("android_id");
    if (id != null) return id;
    byte[] bits = new byte[8];
    try (DataInputStream in = new DataInputStream(new FileInputStream("/dev/urandom"))) {
      in.readFully(bits);
    } catch (IOException e) {
      throw new IllegalStateException("[AnyAndroid] /dev/urandom illisible", e);
    }
    StringBuilder hex = new StringBuilder();
    for (byte b : bits) hex.append(String.format("%02x", b & 0xff));
    id = hex.toString();
    secure.put("android_id", id);
    save("secure");
    return id;
  }

  @Override
  public Bundle call(String method, String arg, Bundle extras) {
    loadDefaults();
    // The verb is what precedes the table's name (GET_secure, LIST_config, SET_ALL_config).
    int sep = method.lastIndexOf('_');
    Map<String, String> table = sep < 0 ? null : tables.get(method.substring(sep + 1));
    if (table == null) return null;
    String verb = method.substring(0, sep);
    if (verb.equals("SET_ALL")) verb = "SET";
    Bundle out = new Bundle();
    synchronized (tables) {
      switch (verb) {
        case "GET":
          boolean ssaid = method.equals("GET_secure") && "android_id".equals(arg);
          out.putString("value", ssaid ? androidId() : table.get(arg));
          return out;
        case "PUT":
          table.put(arg, extras == null ? null : extras.getString("value"));
          save(method.substring(sep + 1));
          break;
        case "DELETE":
          table.remove(arg);
          save(method.substring(sep + 1));
          break;
        case "SET":
          // SET_ALL_config (setAllConfigSettings): the flags under the prefix become exactly those
          // given (the others removed), for a holder of WRITE_DEVICE_CONFIG or
          // WRITE_ALLOWLISTED_DEVICE_CONFIG; the result in KEY_CONFIG_SET_ALL_RETURN.
          if (!method.equals("SET_ALL_config")) return null;
          enforceDeviceConfigWrite();
          String setPrefix = extras == null ? null : extras.getString("_prefix");
          @SuppressWarnings("unchecked")
          Map<String, String> flags = extras == null ? null : (Map<String, String>) extras.getSerializable("_flags");
          if (setPrefix != null) table.keySet().removeIf(k -> k.startsWith(setPrefix) && (flags == null || !flags.containsKey(k)));
          if (flags != null) {
            for (Map.Entry<String, String> e : flags.entrySet()) {
              if (e.getValue() == null) table.remove(e.getKey());
              else table.put(e.getKey(), e.getValue());
            }
          }
          save("config");
          out.putInt("config_set_all_return", 1);  // SET_ALL_RESULT_SUCCESS
          return out;
        case "LIST":
          if (!method.equals("LIST_config")) return null;
          String prefix = extras == null ? null : extras.getString("_prefix");
          HashMap<String, String> found = new HashMap<>();
          for (Map.Entry<String, String> e : table.entrySet()) {
            if (prefix == null || e.getKey().startsWith(prefix)) found.put(e.getKey(), e.getValue());
          }
          out.putSerializable("value", found);
          return out;
        default:
          return null;
      }
    }
    LocationService.settingChanged(method.substring(sep + 1), arg);
    return out;
  }

  /** SettingsProvider.enforceDeviceConfigWritePermission. */
  private void enforceDeviceConfigWrite() {
    int uid = android.os.Binder.getCallingUid();
    if (uid == 0 || uid == 1000) return;
    Object pm = android.os.ServiceManager.getService("package");
    if (pm instanceof PackageService) {
      PackageService packages = (PackageService) pm;
      if (packages.checkUidPermission("android.permission.WRITE_DEVICE_CONFIG", uid) == 0
          || packages.checkUidPermission("android.permission.WRITE_ALLOWLISTED_DEVICE_CONFIG", uid) == 0) {
        return;
      }
    }
    throw new SecurityException("Permission denial to mutate flag, must have root, WRITE_DEVICE_CONFIG, or WRITE_ALLOWLISTED_DEVICE_CONFIG");
  }

  @Override
  public boolean onCreate() {
    return true;
  }

  @Override
  public Cursor query(Uri uri, String[] projection, String selection, String[] selectionArgs, String sortOrder) {
    return null;
  }

  /**
   * SettingsProvider.getType: the table's directory type, or its item's when the URI names a
   * setting (Arguments: content://settings/&lt;table&gt;[/&lt;name&gt;]).
   */
  @Override
  public String getType(Uri uri) {
    java.util.List<String> segments = uri.getPathSegments();
    if (segments.isEmpty() || segments.size() > 2) throw new IllegalArgumentException("Invalid URI: " + uri);
    String table = segments.get(0);
    if (!table.equals("system") && !table.equals("secure") && !table.equals("global")) {
      throw new IllegalArgumentException("Bad root path: " + table);
    }
    return (segments.size() == 1 ? "vnd.android.cursor.dir/" : "vnd.android.cursor.item/") + table;
  }

  @Override
  public Uri insert(Uri uri, ContentValues values) {
    return null;
  }

  @Override
  public int delete(Uri uri, String selection, String[] selectionArgs) {
    return 0;
  }

  @Override
  public int update(Uri uri, ContentValues values, String selection, String[] selectionArgs) {
    return 0;
  }
}
