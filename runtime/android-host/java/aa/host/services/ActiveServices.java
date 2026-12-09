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
 * <p>Not done: bound services (bindService), services of other packages (another process),
 * restarts of sticky services (the process never dies under them), the foreground-service
 * deadlines and their notification (setServiceForeground is not implemented), implicit intents
 * (refused by ContextImpl.validateServiceIntent since Android 5 anyway).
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

    ServiceRecord(ComponentName name, ServiceInfo serviceInfo) {
      this.name = name;
      this.serviceInfo = serviceInfo;
    }
  }

  private final PackageService packages;
  private final Map<ComponentName, ServiceRecord> byName = new HashMap<>();

  ActiveServices(PackageService packages) {
    this.packages = packages;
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
    Reflect.call(thread(), "scheduleStopService", r.token);
    return true;
  }

  /** stopServiceLocked: 1 when a started service was stopped, 0 otherwise. */
  int stopService(Intent service) {
    ComponentName name = service.getComponent();
    ServiceRecord r;
    synchronized (byName) {
      r = name == null ? null : byName.remove(name);
    }
    if (r == null) return 0;
    Reflect.call(thread(), "scheduleStopService", r.token);
    return 1;
  }
}
