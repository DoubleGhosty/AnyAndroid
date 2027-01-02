package aa.host;

import aa.host.services.AccessibilityService;
import aa.host.services.AccountService;
import aa.host.services.ActivityService;
import aa.host.services.ActivityTaskService;
import aa.host.services.AlarmService;
import aa.host.services.PlatformCompatService;
import aa.host.services.PowerService;
import aa.host.services.ThermalService;
import aa.host.services.AudioService;
import aa.host.services.ContentService;
import aa.host.services.DisplayService;
import aa.host.services.InputMethodService;
import aa.host.services.InputService;
import aa.host.services.NotificationService;
import aa.host.services.PackageService;
import aa.host.services.PermissionService;
import aa.host.services.ShortcutService;
import aa.host.services.SystemCaches;
import aa.host.services.TrustService;
import aa.host.services.UserService;
import aa.host.services.SystemFeatures;
import aa.host.services.WindowService;
import android.content.pm.SystemFeaturesCache;
import android.os.ServiceManager;
import com.android.internal.os.ApplicationSharedMemory;

/**
 * AnyAndroid's stand-in for system_server (ADR-006): registers the local system services in the
 * process's service manager. The CLI calls {@link #start} once libcore is up, with the path of
 * the application's APK in the virtual file system.
 */
public final class SystemServer {
  /**
   * The application's uid: the one Os.getuid() reports (u0_a0, or the system shared user its
   * manifest declares, android.uid.system for Settings).
   */
  public static final int APP_UID = android.os.Process.myUid();

  private SystemServer() {}

  public static void start(String apkPath) {
    // What ApplicationThread.bindApplication installs before anything else
    // (the shared memory is the one system_server would have created).
    ApplicationSharedMemory memory = ApplicationSharedMemory.create();
    ApplicationSharedMemory.setInstance(memory);
    SystemCaches.init(memory);
    SystemFeaturesCache features = new SystemFeaturesCache(SystemFeatures.list());
    SystemFeaturesCache.setInstance(features);
    // What bindApplication reads back from the shared memory (SystemServer.startOtherServices).
    memory.writeSystemFeaturesCache(features.getSdkFeatureVersions());
    PackageService packages = new PackageService(apkPath);
    ServiceManager.addService("package", packages);
    PermissionService permissionService = new PermissionService(packages);
    ServiceManager.addService("permissionmgr", permissionService);
    aa.host.services.AppOpsService appOps = new aa.host.services.AppOpsService(packages, permissionService);
    ServiceManager.addService("appops", appOps);
    aa.host.services.PermissionCheckerService checker =
        new aa.host.services.PermissionCheckerService(packages, permissionService, appOps);
    ServiceManager.addService("permission_checker", checker);
    ServiceManager.addService("window", new WindowService());
    ServiceManager.addService("display", new DisplayService());
    ServiceManager.addService("input", new InputService());
    ServiceManager.addService("input_method", new InputMethodService(packages));
    ServiceManager.addService("textservices", new aa.host.services.TextServicesService(packages));
    ServiceManager.addService("accessibility", new AccessibilityService(packages));
    ServiceManager.addService("trust", new TrustService());
    ServiceManager.addService("supervision", new aa.host.services.SupervisionService());
    ServiceManager.addService("rollback", new aa.host.services.RollbackService(packages));
    ServiceManager.addService("device_identifiers", new aa.host.services.DeviceIdentifiersService(packages));
    ServiceManager.addService("grammatical_inflection", new aa.host.services.GrammaticalInflectionService(packages));
    AlarmService alarms = new AlarmService(packages);
    ServiceManager.addService("alarm", alarms);
    AudioService audio = new AudioService(packages);
    ServiceManager.addService("audio", audio);
    ServiceManager.addService("media.audio_policy", new aa.host.services.AudioPolicyService(packages, appOps, checker, audio));
    ServiceManager.addService("media.camera", new aa.host.services.CameraService(packages, appOps, checker));
    ServiceManager.addService(aa.host.SensorAccess.SERVICE, new aa.host.services.SensorService(packages));
    ServiceManager.addService("vibrator_manager", new aa.host.services.VibratorManagerService(packages));
    ServiceManager.addService("content", new ContentService(packages));
    NotificationService notifications = new NotificationService(packages);
    ServiceManager.addService("notification", notifications);
    ActivityService activity = new ActivityService(packages, alarms, notifications);
    aa.host.services.PackageInstallerService.activity = activity;
    ServiceManager.addService("activity", activity);
    aa.host.services.SystemBroadcasts.start(activity);
    aa.host.services.DisplayService.startSensor();
    ServiceManager.addService("account", new AccountService(packages, activity));
    ActivityTaskService.sActivityService = activity;
    ServiceManager.addService("activity_task", new ActivityTaskService());
    ServiceManager.addService("shortcut", new ShortcutService(packages));
    ServiceManager.addService("user", new UserService(packages));
    ServiceManager.addService("overlay", new aa.host.services.OverlayService());
    ServiceManager.addService("mount", new aa.host.services.StorageService(packages));
    ServiceManager.addService("telephony.registry", new aa.host.services.TelephonyRegistryService());
    ServiceManager.addService("statsmanager", new aa.host.services.StatsManagerService(packages));
    ServiceManager.addService("lock_settings", new aa.host.services.LockSettingsService(packages));
    ServiceManager.addService("color_display", new aa.host.services.ColorDisplayService(packages));
    ServiceManager.addService("device_policy", new aa.host.services.DevicePolicyService());
    ServiceManager.addService("network_management", new aa.host.services.NetworkManagementService());
    ServiceManager.addService("appwidget", new aa.host.services.AppWidgetService(packages));
    ServiceManager.addService("batterystats", new aa.host.services.BatteryStatsService(packages));
    ServiceManager.addService("batteryproperties", new aa.host.services.BatteryPropertiesService());
    ServiceManager.addService("safety_center", new aa.host.services.SafetyCenterService(packages));
    ServiceManager.addService("slice", new aa.host.services.SliceService(packages));
    ServiceManager.addService("usb", new aa.host.services.UsbService());
    ServiceManager.addService("storagestats", new aa.host.services.StorageStatsService(packages));
    ServiceManager.addService("power", new PowerService(packages));
    ServiceManager.addService("thermalservice", new ThermalService());
    ServiceManager.addService("platform_compat", new PlatformCompatService(packages));
    ActivityService.setAppOps(appOps);
    ServiceManager.addService("usagestats", new aa.host.services.UsageStatsService(packages, appOps));
    aa.host.services.ConnectivityService connectivity = new aa.host.services.ConnectivityService(packages, activity);
    ServiceManager.addService("connectivity", connectivity);
    ServiceManager.addService("wifi", new aa.host.services.WifiService(packages));
    ServiceManager.addService("netstats", new aa.host.services.NetworkStatsService(packages, appOps));
    ServiceManager.addService("netpolicy", new aa.host.services.NetworkPolicyService(packages));
    ServiceManager.addService("app_function", new aa.host.services.AppFunctionService(packages));
    ServiceManager.addService("auth", new aa.host.services.AuthService(packages, appOps));
    ServiceManager.addService("fingerprint", new aa.host.services.FingerprintService(packages));
    ServiceManager.addService("statusbar", new aa.host.services.StatusBarService(packages));
    ServiceManager.addService("restrictions", new aa.host.services.RestrictionsService(packages));
    ServiceManager.addService("clipboard", new aa.host.services.ClipboardService(packages, activity));
    // SystemServer.startOtherServices: WebViewUpdateService only on a device with the WebView feature.
    if (aa.host.webkit.WebViewHost.available()) {
      ServiceManager.addService("webviewupdate", new aa.host.services.WebViewUpdateService(packages));
    }
    ServiceManager.addService("media_session", new aa.host.services.MediaSessionService(packages, audio));
    ServiceManager.addService("media_router", new aa.host.services.MediaRouterService(packages, audio));
    ServiceManager.addService("advanced_protection", new aa.host.services.AdvancedProtectionService(packages));
    ServiceManager.addService("domain_verification", new aa.host.services.DomainVerificationService(packages));
    ServiceManager.addService("texttospeech", new aa.host.services.TextToSpeechService(activity));
    ServiceManager.addService("speech_recognition", new aa.host.services.SpeechRecognitionService(activity, packages, permissionService));
    aa.host.services.JobSchedulerService jobs = new aa.host.services.JobSchedulerService(packages, activity);
    ServiceManager.addService("jobscheduler", jobs);
    aa.host.services.ConnectivityService.start(connectivity, aa.host.services.JobSchedulerService.networkListener(jobs));
    ServiceManager.addService("location", new aa.host.services.LocationService(packages, appOps));
    ServiceManager.addService("uri_grants", new aa.host.services.UriGrantsService(packages, activity));
    ServiceManager.addService("deviceidle", new aa.host.services.DeviceIdleService(packages));
    ServiceManager.addService("legacy_permission", new aa.host.services.LegacyPermissionService(packages));
    ServiceManager.addService("role", new aa.host.services.RoleService(packages));
    ServiceManager.addService("ecm_enhanced_confirmation", new aa.host.services.EnhancedConfirmationService());
    ServiceManager.addService("crossprofileapps", new aa.host.services.CrossProfileAppsService(packages));
    ServiceManager.addService("uimode", new aa.host.services.UiModeService());
    ServiceManager.addService("time_detector", new aa.host.services.TimeDetectorService(packages));
    ServiceManager.addService("time_zone_detector", new aa.host.services.TimeZoneDetectorService(packages));
    // keystore2, then the JCA providers that reach it, as ZygoteInit.warmUpJcaProviders installs
    // them in every process before it becomes an application's.
    ServiceManager.addService(aa.host.services.KeystoreService.NAME, new aa.host.services.KeystoreService(packages));
    ServiceManager.addService(aa.host.services.GateKeeperService.NAME, new aa.host.services.GateKeeperService());
    if (aa.host.services.SystemFeatures.has("android.software.print")) {
      ServiceManager.addService("print", new aa.host.services.PrintManagerService(packages, activity));
    }
    ServiceManager.addService("app_search", new aa.host.services.AppSearchService(packages));
    Reflect.callStatic(Reflect.type("android.security.keystore2.AndroidKeyStoreProvider"), "install");
    aa.host.services.PackageChanges.start(packages);
  }
}
