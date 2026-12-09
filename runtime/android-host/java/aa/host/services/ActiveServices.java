package aa.host.services;

import aa.host.Reflect;
import android.content.ComponentName;
import android.content.Intent;
import android.content.pm.ParceledListSlice;
import android.content.pm.ServiceInfo;
import android.os.Binder;
import android.os.IBinder;
import java.util.ArrayList;
import java.util.HashMap;
import java.util.List;
import java.util.Map;

/**
 * Started services of the application: com.android.server.am.ActiveServices of
 * android-17.0.0_r1, for the one process AnyAndroid runs.
 *
 * <p>What is reproduced: startServiceLocked for an explicit intent of the application
 * (retrieveServiceLocked through the package manager; a service not found gives null), the
 * creation of the ServiceRecord and of its token, IApplicationThread.scheduleCreateService the
 * first time (realStartServiceLocked), then scheduleServiceArgs with a new start id each time
 * (sendServiceArgsLocked); stopServiceToken, which only stops when the start id is the last one
 * delivered (or negative), and stopService; both end with scheduleStopService
 * (bringDownServiceLocked). serviceDoneExecuting is accepted (no ANR timeouts here).
 *
 * <p>Foreground (setServiceForegroundInnerLocked): startForeground needs a notification and,
 * from target SDK 28, FOREGROUND_SERVICE; the type must be a subset of the manifest's and pass
 * the framework's ForegroundServiceTypePolicy (a missing type from target SDK 34 is refused);
 * the notification is posted by the notification service with FLAG_FOREGROUND_SERVICE
 * (applyForegroundServiceNotificationLocked). stopForeground removes it (STOP_FOREGROUND_REMOVE)
 * or leaves it without the flag; stopping the service cancels it.
 *
 * <p>Not done: bound services (bindService), services of other packages (another process),
 * restarts of sticky services (the process never dies under them), the foreground-service
 * deadlines (startForegroundService without startForeground, short services), the deferral of
 * the notification, the background start restrictions, implicit intents (refused by
 * ContextImpl.validateServiceIntent since Android 5 anyway).
 */
final class ActiveServices {
  /** ActivityManager.PROCESS_STATE_TOP: the application's process is the one in front. */
  private static final int PROCESS_STATE_TOP = 2;
  /** ActivityManagerService.STOCK_PM_FLAGS: GET_SHARED_LIBRARY_FILES. */
  private static final long STOCK_PM_FLAGS = 0x400;

  /** ServiceRecord, as far as a started service needs it. */
  static final class ServiceRecord {
    final ComponentName name;
    final ServiceInfo serviceInfo;
    final IBinder token = new Binder();
    int lastStartId;
    boolean isForeground;
    int foregroundId;
    android.app.Notification foregroundNoti;
    int foregroundServiceType;

    ServiceRecord(ComponentName name, ServiceInfo serviceInfo) {
      this.name = name;
      this.serviceInfo = serviceInfo;
    }
  }

  /** Notification.FLAG_FOREGROUND_SERVICE; Service.STOP_FOREGROUND_REMOVE, STOP_FOREGROUND_DETACH. */
  private static final int FLAG_FOREGROUND_SERVICE = 0x40;
  private static final int STOP_FOREGROUND_REMOVE = 1;
  private static final int STOP_FOREGROUND_DETACH = 2;
  /** ServiceInfo.FOREGROUND_SERVICE_TYPE_MANIFEST, FOREGROUND_SERVICE_TYPE_SHORT_SERVICE. */
  private static final int FOREGROUND_SERVICE_TYPE_MANIFEST = -1;
  private static final int FOREGROUND_SERVICE_TYPE_SHORT_SERVICE = 0x800;
  /** ForegroundServiceTypePolicy.FGS_TYPE_POLICY_CHECK_*. */
  private static final int FGS_TYPE_POLICY_CHECK_DEPRECATED = 2;
  private static final int FGS_TYPE_POLICY_CHECK_DISABLED = 3;
  private static final int FGS_TYPE_POLICY_CHECK_PERMISSION_DENIED_PERMISSIVE = 4;
  private static final int FGS_TYPE_POLICY_CHECK_PERMISSION_DENIED_ENFORCED = 5;

  private final PackageService packages;
  private final NotificationService notifications;
  private final Map<ComponentName, ServiceRecord> byName = new HashMap<>();

  ActiveServices(PackageService packages, NotificationService notifications) {
    this.packages = packages;
    this.notifications = notifications;
    if (notifications != null) notifications.setActiveServices(this);
  }

  /** The process's ApplicationThread, set when the application attaches. */
  private static Object thread() {
    Object thread = ActivityTaskService.sApplicationThread;
    if (thread == null) throw new IllegalStateException("[AnyAndroid] service démarré avant l'attachement du processus");
    return thread;
  }

  /** startServiceLocked: the component started, or null when no such service exists. */
  ComponentName startService(Intent service, String resolvedType, boolean fgRequired, String callingPackage) {
    ComponentName name = service.getComponent();
    if (name == null) {
      System.err.println("W/ActivityManager: [AnyAndroid] service implicite non résolu : " + service);
      return null;
    }
    ServiceRecord r;
    boolean create;
    int startId;
    synchronized (byName) {
      r = byName.get(name);
      create = r == null;
      if (create) {
        ServiceInfo info = packages.getServiceInfo(name, STOCK_PM_FLAGS, 0);
        if (info == null) {
          System.err.println("W/ActivityManager: Unable to start service " + service + " U=0: not found");
          return null;
        }
        r = new ServiceRecord(name, info);
        byName.put(name, r);
      }
      startId = ++r.lastStartId;
    }
    Object thread = thread();
    if (create) {
      Object compat = Reflect.getStatic(Reflect.type("android.content.res.CompatibilityInfo"), "DEFAULT_COMPATIBILITY_INFO");
      Reflect.call(thread, "scheduleCreateService", r.token, r.serviceInfo, compat, PROCESS_STATE_TOP);
    }
    // ServiceRecord.StartItem: taskRemoved false, the start id, no flags (first delivery).
    Object args = Reflect.newInstance(Reflect.type("android.app.ServiceStartArgs"), false, startId, 0, service);
    List<Object> list = new ArrayList<>();
    list.add(args);
    Reflect.call(thread, "scheduleServiceArgs", r.token, new ParceledListSlice<>(list));
    return name;
  }

  /** stopServiceToken: stops only for the last start id delivered (or a negative one). */
  boolean stopServiceToken(ComponentName className, IBinder token, int startId) {
    ServiceRecord r;
    synchronized (byName) {
      r = className == null ? null : byName.get(className);
      if (r == null || r.token != token) return false;
      if (startId >= 0 && r.lastStartId != startId) return false;
      byName.remove(className);
    }
    bringDown(r);
    return true;
  }

  /** bringDownServiceLocked: the foreground notification goes, then the service is stopped. */
  private void bringDown(ServiceRecord r) {
    cancelForegroundNotification(r);
    Reflect.call(thread(), "scheduleStopService", r.token);
  }

  /** cancelForegroundNotificationLocked: unless another foreground service shares its id. */
  private void cancelForegroundNotification(ServiceRecord r) {
    android.app.Notification noti;
    int id;
    synchronized (byName) {
      noti = r.foregroundNoti;
      id = r.foregroundId;
      for (ServiceRecord other : byName.values()) {
        if (other != r && other.isForeground && other.foregroundId == id) return;
      }
      r.isForeground = false;
    }
    if (noti != null && notifications != null) {
      notifications.cancelNotificationInternal(r.name.getPackageName(), null, id, 0, 0);
    }
  }

  /**
   * applyForegroundServiceNotificationLocked: a notification without tag whose id is a
   * foreground service's of the package becomes that service's (FLAG_FOREGROUND_SERVICE).
   */
  boolean applyForegroundServiceNotification(android.app.Notification notification, String tag, int id, String pkg) {
    if (tag != null) return false;
    synchronized (byName) {
      for (ServiceRecord r : byName.values()) {
        if (r.isForeground && r.foregroundId == id && pkg.equals(r.name.getPackageName())) {
          notification.flags |= FLAG_FOREGROUND_SERVICE;
          r.foregroundNoti = notification;
          return true;
        }
      }
    }
    return false;
  }

  /** setServiceForegroundLocked then setServiceForegroundInnerLocked (startForeground, stopForeground). */
  void setServiceForeground(ComponentName className, IBinder token, int id, android.app.Notification notification,
      int flags, int foregroundServiceType) {
    ServiceRecord r;
    synchronized (byName) {
      r = className == null ? null : byName.get(className);
    }
    if (r == null || r.token != token) return;  // findServiceLocked: not this service
    String pkg = r.name.getPackageName();
    int uid = r.serviceInfo.applicationInfo.uid;
    int targetSdk = r.serviceInfo.applicationInfo.targetSdkVersion;
    if (id != 0) {
      if (notification == null) throw new IllegalArgumentException("null notification");
      if (targetSdk >= 28 && packages.checkUidPermission("android.permission.FOREGROUND_SERVICE", uid) != 0) {
        throw new SecurityException("Permission Denial: startForeground from pid=" + android.os.Process.myPid() + ", uid="
            + uid + " requires android.permission.FOREGROUND_SERVICE");
      }
      int manifestType = r.serviceInfo.getForegroundServiceType();
      int startType = foregroundServiceType;
      if (foregroundServiceType == FOREGROUND_SERVICE_TYPE_MANIFEST) foregroundServiceType = manifestType;
      if ((foregroundServiceType & manifestType) != foregroundServiceType) {
        throw new IllegalArgumentException("foregroundServiceType " + String.format("0x%08X", foregroundServiceType)
            + " is not a subset of foregroundServiceType attribute " + String.format("0x%08X", manifestType)
            + " in service element of manifest file");
      }
      if ((foregroundServiceType & FOREGROUND_SERVICE_TYPE_SHORT_SERVICE) != 0
          && foregroundServiceType != FOREGROUND_SERVICE_TYPE_SHORT_SERVICE) {
        System.err.println("W/ActiveServices: startForeground(): FOREGROUND_SERVICE_TYPE_SHORT_SERVICE is combined with "
            + "other types. SHORT_SERVICE will be ignored.");
        foregroundServiceType &= ~FOREGROUND_SERVICE_TYPE_SHORT_SERVICE;
      }
      validateForegroundServiceType(r, foregroundServiceType, startType, uid, targetSdk);
      synchronized (byName) {
        r.isForeground = true;
        r.foregroundId = id;
        r.foregroundNoti = notification;
        r.foregroundServiceType = foregroundServiceType;
      }
      // ServiceRecord.postNotification: posted as the application, by its foreground service.
      if (notifications != null) {
        notifications.enqueueNotificationInternal(pkg, pkg, uid, android.os.Process.myPid(), null, id, notification, 0,
            true);
      }
    } else {
      boolean wasForeground;
      int oldId;
      synchronized (byName) {
        wasForeground = r.isForeground;
        oldId = r.foregroundId;
        if (wasForeground) r.isForeground = false;
      }
      if (!wasForeground) return;
      if ((flags & STOP_FOREGROUND_REMOVE) != 0) {
        if (notifications != null) notifications.cancelNotificationInternal(pkg, null, oldId, 0, 0);
        synchronized (byName) {
          r.foregroundId = 0;
          r.foregroundNoti = null;
        }
      } else if (targetSdk >= 21) {
        if (notifications != null) notifications.removeForegroundServiceFlag(pkg, oldId, 0);
        if ((flags & STOP_FOREGROUND_DETACH) != 0) {
          synchronized (byName) {
            r.foregroundId = 0;
            r.foregroundNoti = null;
          }
        }
      }
    }
  }

  /**
   * validateForegroundServiceType with the framework's ForegroundServiceTypePolicy (its
   * permissions, its compatibility changes for the application's target SDK).
   */
  private void validateForegroundServiceType(ServiceRecord r, int type, int startType, int uid, int targetSdk) {
    android.content.Context context = android.app.ActivityThread.currentSystemContext();
    if (context == null) return;  // no ActivityThread (host self-tests): no policy to ask
    Class<?> policyClass = Reflect.type("android.app.ForegroundServiceTypePolicy");
    Object policy = Reflect.callStatic(policyClass, "getDefaultPolicy");
    Object info = Reflect.call(policy, "getForegroundServiceTypePolicyInfo", type, 0);
    int code = (Integer) Reflect.call(policy, "checkForegroundServiceTypePolicy", context, r.name.getPackageName(), uid,
        android.os.Process.myPid(), true, info);
    String label = (String) Reflect.callStatic(Reflect.type("android.content.pm.ServiceInfo"),
        "foregroundServiceTypeToLabel", type);
    String caller = " callerApp=ProcessRecord{" + r.serviceInfo.processName + "} targetSDK=" + targetSdk;
    switch (code) {
      case FGS_TYPE_POLICY_CHECK_DEPRECATED:
      case FGS_TYPE_POLICY_CHECK_PERMISSION_DENIED_PERMISSIVE:
        System.err.println("W/ActiveServices: Starting FGS with type " + label + " code=" + code + caller);
        break;
      case FGS_TYPE_POLICY_CHECK_DISABLED:
        if (startType == FOREGROUND_SERVICE_TYPE_MANIFEST && type == 0) {
          throw (RuntimeException) Reflect.newInstance(Reflect.type("android.app.MissingForegroundServiceTypeException"),
              "Starting FGS without a type " + caller);
        }
        throw (RuntimeException) Reflect.newInstance(Reflect.type("android.app.InvalidForegroundServiceTypeException"),
            "Starting FGS with type " + label + caller + " has been prohibited");
      case FGS_TYPE_POLICY_CHECK_PERMISSION_DENIED_ENFORCED:
        throw new SecurityException("Starting FGS with type " + label + caller + " requires permissions: "
            + Reflect.call(info, "toPermissionString"));
      default:
        break;
    }
  }

  /** stopServiceLocked: 1 when a started service was stopped, 0 otherwise. */
  int stopService(Intent service) {
    ComponentName name = service.getComponent();
    ServiceRecord r;
    synchronized (byName) {
      r = name == null ? null : byName.remove(name);
    }
    if (r == null) return 0;
    bringDown(r);
    return 1;
  }
}
