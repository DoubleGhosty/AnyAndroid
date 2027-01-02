package aa.host.services;

import aa.host.Reflect;
import android.app.PendingIntent;
import android.content.ComponentName;
import android.content.ContentResolver;
import android.content.Context;
import android.content.Intent;
import android.content.pm.ParceledListSlice;
import android.content.pm.ResolveInfo;
import android.graphics.drawable.Icon;
import android.net.Uri;
import android.os.Binder;
import android.os.Bundle;
import android.os.IBinder;
import android.os.IInterface;
import android.os.RemoteCallbackList;
import android.os.RemoteException;
import android.os.UserHandle;
import android.print.IPrintDocumentAdapter;
import android.print.IPrintJobStateChangeListener;
import android.print.IPrintManager;
import android.print.IPrintServicesChangeListener;
import android.print.IPrinterDiscoveryObserver;
import android.print.PrintAttributes;
import android.print.PrintJobId;
import android.print.PrintJobInfo;
import android.print.PrinterId;
import android.print.PrinterInfo;
import android.printservice.PrintServiceInfo;
import android.printservice.recommendation.IRecommendationsChangeListener;
import android.printservice.recommendation.RecommendationInfo;
import android.provider.Settings;
import java.util.ArrayList;
import java.util.Collection;
import java.util.LinkedHashMap;
import java.util.LinkedHashSet;
import java.util.List;
import java.util.Map;
import java.util.Objects;
import java.util.Set;
import java.util.concurrent.ScheduledExecutorService;
import java.util.concurrent.ScheduledThreadPoolExecutor;
import java.util.concurrent.TimeUnit;
import java.util.function.Supplier;

/**
 * The "print" service: PrintManagerService and its UserState (android-17.0.0_r1), for the one user. An application that prints gets
 * the intent of the print dialog, the image's own ({@link PrintSpoolerLink}); the printers come from the print services
 * ({@link PrintServiceLink}), and the jobs go from the one to the others.
 *
 * <p>The installed print services are read again each time someone asks for them or for printers, rather than when a package
 * changes. Not done: the image's BuiltInPrintService, which would look for network printers by itself, the recommendations of
 * print services to install, instant applications, DISALLOW_PRINTING.
 */
public final class PrintManagerService extends IPrintManager.Stub {
  private static final String SERVICE_INTERFACE = "android.printservice.PrintService";
  private static final String BIND_PRINT_SERVICE = "android.permission.BIND_PRINT_SERVICE";
  private static final String READ_PRINT_SERVICES = "android.permission.READ_PRINT_SERVICES";
  private static final String READ_RECOMMENDATIONS = "android.permission.READ_PRINT_SERVICE_RECOMMENDATIONS";
  private static final String ACCESS_ALL_PRINT_JOBS = "com.android.printspooler.permission.ACCESS_ALL_PRINT_JOBS";
  /** Settings.Secure.DISABLED_PRINT_SERVICES. */
  private static final String DISABLED_PRINT_SERVICES = "disabled_print_services";

  /** PrintManager. */
  private static final String ACTION_PRINT_DIALOG = "android.print.PRINT_DIALOG";
  private static final String EXTRA_PRINT_DIALOG_INTENT = "android.print.intent.extra.EXTRA_PRINT_DIALOG_INTENT";
  private static final String EXTRA_PRINT_DOCUMENT_ADAPTER = "android.print.intent.extra.EXTRA_PRINT_DOCUMENT_ADAPTER";
  /** Intent.EXTRA_PACKAGE_NAME. */
  private static final String EXTRA_PACKAGE_NAME = "android.intent.extra.PACKAGE_NAME";
  private static final String EXTRA_PRINT_JOB = "android.print.intent.extra.EXTRA_PRINT_JOB";
  private static final int APP_ID_ANY = -2, ENABLED_SERVICES = 1, DISABLED_SERVICES = 2;
  /** PrintJobInfo. */
  private static final int STATE_ANY = -1, STATE_ANY_SCHEDULED = -4, STATE_CREATED = 1, STATE_QUEUED = 2, STATE_FAILED = 6,
      STATE_CANCELED = 7;
  /** PackageManager.GET_SERVICES, GET_META_DATA. */
  private static final int GET_SERVICES = 4, GET_META_DATA = 0x80;
  /** PendingIntent.FLAG_ONE_SHOT, FLAG_CANCEL_CURRENT, FLAG_IMMUTABLE. */
  private static final int PENDING_FLAGS = 1 << 30 | 1 << 28 | 1 << 26;
  /** UserHandle.USER_CURRENT. */
  private static final int USER_CURRENT = -2;
  private static final int SYSTEM_UID = 1000, SHELL_UID = 2000;
  private static final long SERVICE_RESTART_DELAY_MS = 500;

  private final PackageService packages;
  private final ActiveServices services;
  private final PrintSpoolerLink spooler;
  private final Links links = new Links();
  /** What the print services and the listeners are told, in order. No call to the spooler, which waits for an answer. */
  private final ScheduledExecutorService main = thread("PrintManager");
  private final ScheduledExecutorService background = thread("PrintManagerBackground");

  private final Object lock = new Object();
  private boolean obsoleteRemoved;
  private final Map<ComponentName, PrintServiceInfo> installed = new LinkedHashMap<>();
  private final Set<ComponentName> disabled = new LinkedHashSet<>();
  private final Map<ComponentName, PrintServiceLink> active = new LinkedHashMap<>();
  /** PrintJobForAppCache: the jobs of the applications that run, by application. */
  private final Map<Integer, List<PrintJobInfo>> jobs = new LinkedHashMap<>();
  private Discovery discovery;

  private final RemoteCallbackList<IPrintJobStateChangeListener> jobListeners = new RemoteCallbackList<>();
  private final RemoteCallbackList<IPrintServicesChangeListener> serviceListeners = new RemoteCallbackList<>();

  public PrintManagerService(PackageService packages, ActivityService activity) {
    this.packages = packages;
    this.services = activity.activeServices();
    this.spooler = new PrintSpoolerLink(services, links);
    packages.changes.onAnyChange(() -> {  // PackageMonitor; nothing to do until someone has printed
      synchronized (lock) {
        if (!installed.isEmpty()) update();
      }
    });
  }

  private static ScheduledExecutorService thread(String name) {
    return new ScheduledThreadPoolExecutor(1, r -> {
      Thread t = new Thread(r, name);
      t.setDaemon(true);
      return t;
    });
  }

  private static Runnable logged(Runnable r) {
    return () -> {
      try {
        r.run();
      } catch (RuntimeException e) {
        System.err.println("E/PrintManagerService: " + e);
        e.printStackTrace();
      }
    };
  }

  private void post(Runnable r) {
    main.execute(logged(r));
  }

  /** Binder.clearCallingIdentity around it. */
  static void asSystem(Runnable r) {
    asSystem(() -> {
      r.run();
      return null;
    });
  }

  static <T> T asSystem(Supplier<T> s) {
    long identity = Binder.clearCallingIdentity();
    try {
      return s.get();
    } finally {
      Binder.restoreCallingIdentity(identity);
    }
  }

  // --- Who calls ------------------------------------------------------------------------------------

  private static void checkUser(int userId) {
    if (userId != 0 && userId != USER_CURRENT) throw new SecurityException("Cannot print as user " + userId);
  }

  private static int callingApp() {
    return Binder.getCallingUid() % 100000;
  }

  private void enforce(String permission) {
    if (packages.checkUidPermission(permission, Binder.getCallingUid()) != 0) {
      throw new SecurityException("uid " + Binder.getCallingUid() + " does not have " + permission + ".");
    }
  }

  /** resolveCallingAppEnforcingPermissions: its own jobs, or those of all with the permission. */
  private void checkApp(int appId) {
    int calling = callingApp();
    if (calling == 0 || calling == SHELL_UID || calling == SYSTEM_UID || appId == calling) return;
    if (packages.checkUidPermission(ACCESS_ALL_PRINT_JOBS, Binder.getCallingUid()) != 0) {
      throw new SecurityException("Call from app " + calling + " as app " + appId + " without " + ACCESS_ALL_PRINT_JOBS);
    }
  }

  private static void checkShell() {
    int uid = Binder.getCallingUid();
    if (uid != SHELL_UID && uid != 0) throw new SecurityException("Can only be called by uid " + SHELL_UID + " or 0");
  }

  // --- Jobs -----------------------------------------------------------------------------------------

  @Override
  public Bundle print(String printJobName, IPrintDocumentAdapter adapter, PrintAttributes attributes, String packageName, int appId,
      int userId) {
    Objects.requireNonNull(adapter);
    if (printJobName == null || printJobName.isEmpty()) throw new IllegalArgumentException();
    if (packageName == null || packageName.isEmpty()) throw new IllegalArgumentException();
    checkUser(userId);
    checkApp(appId);
    String[] callers = packages.getPackagesForUid(Binder.getCallingUid());
    if (callers == null || !List.of(callers).contains(packageName)) {
      throw new IllegalArgumentException("packageName has to belong to the caller");
    }
    return asSystem(() -> print(printJobName, adapter.asBinder(), attributes, packageName, appId));
  }

  private Bundle print(String label, IBinder adapter, PrintAttributes attributes, String packageName, int appId) {
    removeObsoleteJobs();
    PrintJobInfo job = new PrintJobInfo();
    job.setId(new PrintJobId());
    job.setAppId(appId);
    job.setLabel(label);
    job.setAttributes(attributes);
    job.setState(STATE_CREATED);
    job.setCopies(1);
    job.setCreationTime(System.currentTimeMillis());
    try {
      // Until the application goes: what it can still ask about.
      adapter.linkToDeath(() -> {
        synchronized (lock) {
          jobs.remove(appId);
        }
      }, 0);
    } catch (RemoteException e) {
      return null;
    }
    synchronized (lock) {
      jobs.computeIfAbsent(appId, k -> new ArrayList<>()).add(job);
    }

    Intent intent = new Intent(ACTION_PRINT_DIALOG);
    intent.setData(Uri.parse("printjob:" + job.getId().flattenToString()));
    Bundle extras = new Bundle();
    extras.putBinder(EXTRA_PRINT_DOCUMENT_ADAPTER, adapter);
    Reflect.call(extras, "putParcelable", EXTRA_PRINT_JOB, job);
    extras.putString(EXTRA_PACKAGE_NAME, packageName);
    intent.putExtras(extras);
    PendingIntent dialog = PendingIntent.getActivityAsUser(context(), 0, intent, PENDING_FLAGS, null, UserHandle.of(0));
    Bundle result = new Bundle();
    Reflect.call(result, "putParcelable", EXTRA_PRINT_JOB, job);
    Reflect.call(result, "putParcelable", EXTRA_PRINT_DIALOG_INTENT, dialog.getIntentSender());
    return result;
  }

  /** handleUserUnlocked: those of the last time, which no application asks for any more. */
  private void removeObsoleteJobs() {
    synchronized (lock) {
      if (obsoleteRemoved) return;
      obsoleteRemoved = true;
    }
    background.execute(logged(() -> {
      List<ComponentName> names;
      synchronized (lock) {
        update();
        names = new ArrayList<>(installed.keySet());
      }
      spooler.pruneApprovedPrintServices(names);
      spooler.removeObsoletePrintJobs();
    }));
  }

  private PrintJobInfo cached(PrintJobId id, int appId) {
    synchronized (lock) {
      for (PrintJobInfo job : jobs.getOrDefault(appId, List.of())) if (job.getId().equals(id)) return job;
    }
    return null;
  }

  /** What the print services wrote there is not the application's business. */
  private static PrintJobInfo forApplication(PrintJobInfo job) {
    if (job != null) {
      job.setTag(null);
      job.setAdvancedOptions(null);
    }
    return job;
  }

  @Override
  public List<PrintJobInfo> getPrintJobInfos(int appId, int userId) {
    checkUser(userId);
    checkApp(appId);
    return asSystem(() -> {
      Map<PrintJobId, PrintJobInfo> out = new LinkedHashMap<>();
      synchronized (lock) {
        for (Map.Entry<Integer, List<PrintJobInfo>> app : jobs.entrySet()) {
          if (appId != APP_ID_ANY && app.getKey() != appId) continue;
          for (PrintJobInfo job : app.getValue()) out.put(job.getId(), forApplication(job));
        }
      }
      List<PrintJobInfo> spooled = spooler.getPrintJobInfos(null, STATE_ANY, appId);
      if (spooled != null) for (PrintJobInfo job : spooled) out.put(job.getId(), forApplication(job));
      return new ArrayList<>(out.values());
    });
  }

  private PrintJobInfo job(PrintJobId id, int appId) {
    PrintJobInfo job = cached(id, appId);
    return forApplication(job != null ? job : spooler.getPrintJobInfo(id, appId));
  }

  @Override
  public PrintJobInfo getPrintJobInfo(PrintJobId id, int appId, int userId) {
    if (id == null) return null;
    checkUser(userId);
    checkApp(appId);
    return asSystem(() -> job(id, appId));
  }

  @Override
  public void cancelPrintJob(PrintJobId id, int appId, int userId) {
    if (id == null) return;
    checkUser(userId);
    checkApp(appId);
    asSystem(() -> {
      PrintJobInfo job = spooler.getPrintJobInfo(id, appId);
      if (job == null) return;
      spooler.setPrintJobCancelling(id, true);
      if (job.getState() == STATE_FAILED) {
        // No print service has it any more.
        spooler.setPrintJobState(id, STATE_CANCELED, null);
        return;
      }
      PrintServiceLink service = job.getPrinterId() == null ? null : serviceOf(job.getPrinterId());
      if (service != null) service.onRequestCancelPrintJob(job);
    });
  }

  @Override
  public void restartPrintJob(PrintJobId id, int appId, int userId) {
    if (id == null) return;
    checkUser(userId);
    checkApp(appId);
    asSystem(() -> {
      PrintJobInfo job = job(id, appId);
      if (job != null && job.getState() == STATE_FAILED) spooler.setPrintJobState(id, STATE_QUEUED, null);
    });
  }

  /** com.android.internal.R.string.reason_service_unavailable. */
  private static String unavailable() {
    Object resources = Reflect.call(context(), "getResources");
    int id = (Integer) Reflect.call(resources, "getIdentifier", "reason_service_unavailable", "string", "android");
    return (String) Reflect.call(resources, "getString", id);
  }

  // --- Listeners ------------------------------------------------------------------------------------

  private interface Notice<T> {
    void tell(T listener, Object cookie) throws RemoteException;
  }

  private static <T extends IInterface> void broadcast(RemoteCallbackList<T> listeners, Notice<T> notice) {
    int count = listeners.beginBroadcast();
    for (int i = 0; i < count; i++) {
      try {
        notice.tell(listeners.getBroadcastItem(i), listeners.getBroadcastCookie(i));
      } catch (RemoteException e) {
        System.err.println("E/UserState: Error notifying a listener: " + e);
      }
    }
    listeners.finishBroadcast();
  }

  @Override
  public void addPrintJobStateChangeListener(IPrintJobStateChangeListener listener, int appId, int userId) {
    Objects.requireNonNull(listener);
    checkUser(userId);
    checkApp(appId);
    jobListeners.register(listener, appId);
  }

  @Override
  public void removePrintJobStateChangeListener(IPrintJobStateChangeListener listener, int userId) {
    Objects.requireNonNull(listener);
    checkUser(userId);
    jobListeners.unregister(listener);
  }

  @Override
  public void addPrintServicesChangeListener(IPrintServicesChangeListener listener, int userId) {
    Objects.requireNonNull(listener);
    enforce(READ_PRINT_SERVICES);
    checkUser(userId);
    serviceListeners.register(listener, null);
  }

  @Override
  public void removePrintServicesChangeListener(IPrintServicesChangeListener listener, int userId) {
    Objects.requireNonNull(listener);
    enforce(READ_PRINT_SERVICES);
    checkUser(userId);
    serviceListeners.unregister(listener);
  }

  // --- Print services -------------------------------------------------------------------------------

  private static Context context() {
    return android.app.ActivityThread.currentSystemContext();
  }

  private static ContentResolver resolver() {
    return context().getContentResolver();
  }

  private PrintServiceLink serviceOf(PrinterId printer) {
    synchronized (lock) {
      return active.get(printer.getServiceName());
    }
  }

  /** updateIfNeededLocked, under the lock: the print services there are, those the user has turned off, and a link to each other. */
  private void update() {
    Map<ComponentName, PrintServiceInfo> found = new LinkedHashMap<>();
    ParceledListSlice<?> slice = packages.queryIntentServices(new Intent(SERVICE_INTERFACE), null, GET_SERVICES | GET_META_DATA, 0);
    for (Object o : slice.getList()) {
      ResolveInfo service = (ResolveInfo) o;
      ComponentName name = new ComponentName(service.serviceInfo.packageName, service.serviceInfo.name);
      if (BIND_PRINT_SERVICE.equals(service.serviceInfo.permission)) {
        found.put(name, PrintServiceInfo.create(context(), service));
      } else {
        System.err.println("W/UserState: Skipping print service " + name.flattenToShortString() + " since it does not require permission "
            + BIND_PRINT_SERVICE);
      }
    }
    disabled.clear();
    String setting = Settings.Secure.getString(resolver(), DISABLED_PRINT_SERVICES);
    for (String s : setting == null ? new String[0] : setting.split(":")) {
      ComponentName name = ComponentName.unflattenFromString(s);
      if (name != null) disabled.add(name);
    }
    boolean changed = !found.keySet().equals(installed.keySet());
    installed.clear();
    installed.putAll(found);

    for (ComponentName name : installed.keySet()) {
      if (disabled.contains(name) || active.containsKey(name)) continue;
      PrintServiceLink service = new PrintServiceLink(name, services, spooler, this::post, links);
      active.put(name, service);
      changed = true;
      if (discovery != null) discovery.added(service);
    }
    for (PrintServiceLink service : new ArrayList<>(active.values())) {
      ComponentName name = service.componentName();
      if (installed.containsKey(name) && !disabled.contains(name)) continue;
      active.remove(name);
      changed = true;
      remove(service);
    }
    if (changed) post(() -> broadcast(serviceListeners, (listener, cookie) -> listener.onPrintServicesChanged()));
  }

  /** removeServiceLocked. */
  private void remove(PrintServiceLink service) {
    failJobs(service.componentName());
    if (discovery != null) discovery.removePrintersOf(service.componentName());
    service.destroy();
  }

  /** failActivePrintJobsForService. */
  private void failJobs(ComponentName name) {
    background.execute(logged(() -> {
      List<PrintJobInfo> scheduled = spooler.getPrintJobInfos(name, STATE_ANY_SCHEDULED, APP_ID_ANY);
      if (scheduled == null) return;
      for (PrintJobInfo job : scheduled) spooler.setPrintJobState(job.getId(), STATE_FAILED, unavailable());
    }));
  }

  @Override
  public List<PrintServiceInfo> getPrintServices(int selectionFlags, int userId) {
    if ((selectionFlags & ~(ENABLED_SERVICES | DISABLED_SERVICES)) != 0) throw new IllegalArgumentException("flags " + selectionFlags);
    enforce(READ_PRINT_SERVICES);
    checkUser(userId);
    return asSystem(() -> {
      synchronized (lock) {
        update();
        List<PrintServiceInfo> out = new ArrayList<>();
        for (Map.Entry<ComponentName, PrintServiceInfo> e : installed.entrySet()) {
          boolean enabled = active.containsKey(e.getKey());
          e.getValue().setIsEnabled(enabled);
          if ((selectionFlags & (enabled ? ENABLED_SERVICES : DISABLED_SERVICES)) != 0) out.add(e.getValue());
        }
        return out.isEmpty() ? null : out;
      }
    });
  }

  @Override
  public void setPrintServiceEnabled(ComponentName name, boolean enabled, int userId) {
    checkUser(userId);
    int app = callingApp();
    if (app != SYSTEM_UID && app != packages.getPackageUid(PrintSpoolerLink.PACKAGE, 0, 0)) {
      throw new SecurityException("Only system and print spooler can call this");
    }
    Objects.requireNonNull(name);
    asSystem(() -> {
      synchronized (lock) {
        update();
        if (enabled ? !disabled.remove(name) : !installed.containsKey(name) || !disabled.add(name)) return;
        List<String> names = new ArrayList<>();
        for (ComponentName d : disabled) names.add(d.flattenToShortString());
        Settings.Secure.putString(resolver(), DISABLED_PRINT_SERVICES, String.join(":", names));
        update();
      }
    });
  }

  @Override
  public boolean isPrintServiceEnabled(ComponentName name, int userId) {
    String[] callers = packages.getPackagesForUid(Binder.getCallingUid());
    if (callers == null || !List.of(callers).contains(name.getPackageName())) {
      throw new SecurityException("PrintService does not share UID with caller.");
    }
    checkUser(userId);
    return asSystem(() -> {
      synchronized (lock) {
        update();
        return !disabled.contains(name);
      }
    });
  }

  @Override
  public List<RecommendationInfo> getPrintServiceRecommendations(int userId) {
    enforce(READ_RECOMMENDATIONS);
    checkUser(userId);
    return null;
  }

  @Override
  public void addPrintServiceRecommendationsChangeListener(IRecommendationsChangeListener listener, int userId) {
    Objects.requireNonNull(listener);
    enforce(READ_RECOMMENDATIONS);
    checkUser(userId);
  }

  @Override
  public void removePrintServiceRecommendationsChangeListener(IRecommendationsChangeListener listener, int userId) {
    Objects.requireNonNull(listener);
    enforce(READ_RECOMMENDATIONS);
    checkUser(userId);
  }

  @Override
  public boolean getBindInstantServiceAllowed(int userId) {
    checkShell();
    return false;
  }

  @Override
  public void setBindInstantServiceAllowed(int userId, boolean allowed) {
    checkShell();
  }

  // --- Printers -------------------------------------------------------------------------------------

  /** PrinterDiscoverySessionMediator: those who look for printers, as one for the print services. Under the lock. */
  private final class Discovery {
    final Map<PrinterId, PrinterInfo> printers = new LinkedHashMap<>();
    final List<IBinder> started = new ArrayList<>();
    final List<PrinterId> tracked = new ArrayList<>();
    final RemoteCallbackList<IPrinterDiscoveryObserver> observers = new RemoteCallbackList<IPrinterDiscoveryObserver>() {
      @Override
      public void onCallbackDied(IPrinterDiscoveryObserver observer, Object cookie) {
        synchronized (lock) {
          stop(observer);
          leave(observer);
        }
      }
    };

    Discovery() {
      for (PrintServiceLink service : active.values()) service.createPrinterDiscoverySession();
    }

    void join(IPrinterDiscoveryObserver observer) {
      observers.register(observer, null);
      if (printers.isEmpty()) return;
      ParceledListSlice<PrinterInfo> known = new ParceledListSlice<>(new ArrayList<>(printers.values()));
      post(() -> {
        try {
          observer.onPrintersAdded(known);
        } catch (RemoteException e) {
          System.err.println("E/UserState: Error sending added printers: " + e);
        }
      });
    }

    void leave(IPrinterDiscoveryObserver observer) {
      observers.unregister(observer);
      if (observers.getRegisteredCallbackCount() != 0 || discovery != this) return;
      for (PrinterId printer : new ArrayList<>(tracked)) untrack(printer);
      if (!started.isEmpty()) for (PrintServiceLink service : active.values()) service.stopPrinterDiscovery();
      for (PrintServiceLink service : active.values()) service.destroyPrinterDiscoverySession();
      discovery = null;
    }

    void start(IPrinterDiscoveryObserver observer, List<PrinterId> first) {
      boolean already = !started.isEmpty();
      started.add(observer.asBinder());
      if (!already) for (PrintServiceLink service : active.values()) service.startPrinterDiscovery(first);
      else if (first != null && !first.isEmpty()) validate(first);
    }

    void stop(IPrinterDiscoveryObserver observer) {
      if (!started.remove(observer.asBinder()) || !started.isEmpty()) return;
      for (PrintServiceLink service : active.values()) service.stopPrinterDiscovery();
    }

    void validate(List<PrinterId> printers) {
      Map<ComponentName, List<PrinterId>> byService = new LinkedHashMap<>();
      for (PrinterId p : printers) byService.computeIfAbsent(p.getServiceName(), k -> new ArrayList<>()).add(p);
      for (Map.Entry<ComponentName, List<PrinterId>> e : byService.entrySet()) {
        PrintServiceLink service = active.get(e.getKey());
        if (service != null) service.validatePrinters(e.getValue());
      }
    }

    void track(PrinterId printer) {
      if (started.isEmpty()) return;
      boolean already = tracked.contains(printer);
      tracked.add(printer);
      PrintServiceLink service = active.get(printer.getServiceName());
      if (!already && service != null) service.startPrinterStateTracking(printer);
    }

    void untrack(PrinterId printer) {
      if (started.isEmpty() || !tracked.remove(printer)) return;
      PrintServiceLink service = active.get(printer.getServiceName());
      if (service != null) service.stopPrinterStateTracking(printer);
    }

    /** onServiceAddedLocked. */
    void added(PrintServiceLink service) {
      service.createPrinterDiscoverySession();
      if (started.isEmpty()) return;
      service.startPrinterDiscovery(null);
      for (PrinterId printer : tracked) {
        if (printer.getServiceName().equals(service.componentName())) service.startPrinterStateTracking(printer);
      }
    }

    void printersAdded(Collection<PrinterInfo> found) {
      List<PrinterInfo> news = new ArrayList<>();
      for (PrinterInfo printer : found) if (!printer.equals(printers.put(printer.getId(), printer))) news.add(printer);
      if (!news.isEmpty()) post(() -> broadcast(observers, (o, c) -> o.onPrintersAdded(new ParceledListSlice<>(news))));
    }

    void printersRemoved(Collection<PrinterId> gone) {
      List<PrinterId> news = new ArrayList<>();
      for (PrinterId printer : gone) if (printers.remove(printer) != null) news.add(printer);
      if (!news.isEmpty()) post(() -> broadcast(observers, (o, c) -> o.onPrintersRemoved(new ParceledListSlice<>(news))));
    }

    void removePrintersOf(ComponentName service) {
      List<PrinterId> gone = new ArrayList<>();
      for (PrinterId printer : printers.keySet()) if (printer.getServiceName().equals(service)) gone.add(printer);
      printersRemoved(gone);
    }
  }

  @Override
  public void createPrinterDiscoverySession(IPrinterDiscoveryObserver observer, int userId) {
    Objects.requireNonNull(observer);
    checkUser(userId);
    asSystem(() -> {
      spooler.clearCustomPrinterIconCache();
      synchronized (lock) {
        update();
        if (discovery == null) discovery = new Discovery();
        discovery.join(observer);
      }
    });
  }

  @Override
  public void destroyPrinterDiscoverySession(IPrinterDiscoveryObserver observer, int userId) {
    Objects.requireNonNull(observer);
    checkUser(userId);
    asSystem(() -> {
      synchronized (lock) {
        if (discovery != null) discovery.leave(observer);
      }
    });
  }

  @Override
  public void startPrinterDiscovery(IPrinterDiscoveryObserver observer, List<PrinterId> first, int userId) {
    Objects.requireNonNull(observer);
    if (first != null) checkNone(first);
    checkUser(userId);
    asSystem(() -> {
      synchronized (lock) {
        if (discovery != null) discovery.start(observer, first);
      }
    });
  }

  @Override
  public void stopPrinterDiscovery(IPrinterDiscoveryObserver observer, int userId) {
    Objects.requireNonNull(observer);
    checkUser(userId);
    asSystem(() -> {
      synchronized (lock) {
        if (discovery != null) discovery.stop(observer);
      }
    });
  }

  private static void checkNone(List<PrinterId> printers) {
    for (PrinterId printer : printers) if (printer == null) throw new NullPointerException("PrinterId");
  }

  @Override
  public void validatePrinters(List<PrinterId> printers, int userId) {
    checkNone(printers);
    checkUser(userId);
    asSystem(() -> {
      synchronized (lock) {
        if (discovery != null) discovery.validate(printers);
      }
    });
  }

  @Override
  public void startPrinterStateTracking(PrinterId printer, int userId) {
    Objects.requireNonNull(printer);
    checkUser(userId);
    asSystem(() -> {
      synchronized (lock) {
        if (discovery != null) discovery.track(printer);
      }
    });
  }

  @Override
  public void stopPrinterStateTracking(PrinterId printer, int userId) {
    Objects.requireNonNull(printer);
    checkUser(userId);
    asSystem(() -> {
      synchronized (lock) {
        if (discovery != null) discovery.untrack(printer);
      }
    });
  }

  @Override
  public Icon getCustomPrinterIcon(PrinterId printer, int userId) {
    Objects.requireNonNull(printer);
    checkUser(userId);
    return asSystem(() -> {
      Icon icon = spooler.getCustomPrinterIcon(printer);
      PrintServiceLink service = icon == null ? serviceOf(printer) : null;
      if (service != null) service.requestCustomPrinterIcon(printer);
      return icon;
    });
  }

  // --- What the spooler and the print services tell ---------------------------------------------------

  private final class Links implements PrintSpoolerLink.Callbacks, PrintServiceLink.Callbacks {
    @Override
    public void onPrintJobQueued(PrintJobInfo job) {
      PrintServiceLink service = serviceOf(job.getPrinterId());
      if (service != null) service.onPrintJobQueued(job);
      else background.execute(logged(() -> spooler.setPrintJobState(job.getId(), STATE_FAILED, unavailable())));
    }

    @Override
    public void onAllPrintJobsForServiceHandled(ComponentName name) {
      PrintServiceLink service;
      synchronized (lock) {
        service = active.get(name);
      }
      if (service != null) service.onAllPrintJobsHandled();
    }

    @Override
    public void onPrintJobStateChanged(PrintJobInfo job) {
      synchronized (lock) {
        List<PrintJobInfo> own = jobs.getOrDefault(job.getAppId(), List.of());
        for (int i = 0; i < own.size(); i++) if (own.get(i).getId().equals(job.getId())) own.set(i, job);
      }
      post(() -> broadcast(jobListeners, (listener, cookie) -> {
        int appId = (Integer) cookie;
        if (appId == APP_ID_ANY || appId == job.getAppId()) listener.onPrintJobStateChanged(job.getId());
      }));
    }

    @Override
    public void onServiceDied(PrintServiceLink service) {
      synchronized (lock) {
        if (!active.remove(service.componentName(), service)) return;
        remove(service);
      }
      main.schedule(logged(() -> {
        synchronized (lock) {
          update();
        }
      }), SERVICE_RESTART_DELAY_MS, TimeUnit.MILLISECONDS);
    }

    @Override
    public void onPrintersAdded(List<PrinterInfo> printers) {
      synchronized (lock) {
        if (discovery != null) discovery.printersAdded(printers);
      }
    }

    @Override
    public void onPrintersRemoved(List<PrinterId> printers) {
      synchronized (lock) {
        if (discovery != null) discovery.printersRemoved(printers);
      }
    }

    @Override
    public void onCustomPrinterIconLoaded(PrinterId id, Icon icon) {
      spooler.onCustomPrinterIconLoaded(id, icon);
      synchronized (lock) {
        PrinterInfo printer = discovery == null ? null : discovery.printers.get(id);
        if (printer != null) discovery.printersAdded(List.of(new PrinterInfo.Builder(printer).incCustomPrinterIconGen().build()));
      }
    }
  }
}
