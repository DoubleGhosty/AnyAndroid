package aa.host.services;

import android.app.IBinderSession;
import android.app.IServiceConnection;
import android.content.ComponentName;
import android.content.Intent;
import android.content.pm.ParceledListSlice;
import android.graphics.drawable.Icon;
import android.os.IBinder;
import android.os.ParcelFileDescriptor;
import android.os.RemoteException;
import android.print.PrintJobId;
import android.print.PrintJobInfo;
import android.print.PrinterId;
import android.print.PrinterInfo;
import android.printservice.IPrintService;
import android.printservice.IPrintServiceClient;
import java.util.ArrayList;
import java.util.List;
import java.util.function.Consumer;

/**
 * RemotePrintService (android-17.0.0_r1): one print service, an application's service that finds printers and prints on them. It is
 * bound while printers are looked for or while it has a job. What is private runs on the thread of `main`, but for `client`. Once
 * the service has died this does nothing more: {@link PrintManagerService} makes another.
 */
final class PrintServiceLink {
  interface Callbacks {
    void onPrintersAdded(List<PrinterInfo> printers);

    void onPrintersRemoved(List<PrinterId> printers);

    void onServiceDied(PrintServiceLink service);

    void onCustomPrinterIconLoaded(PrinterId printer, Icon icon);
  }

  /** Context.BIND_AUTO_CREATE, BIND_FOREGROUND_SERVICE, BIND_ALLOW_INSTANT. */
  private static final long BIND_FLAGS = 0x1 | 0x4000000 | 0x400000;
  /** PrintJobInfo.STATE_ANY_SCHEDULED, PrintManager.APP_ID_ANY. */
  private static final int STATE_ANY_SCHEDULED = -4, APP_ID_ANY = -2;

  private final ComponentName name;
  private final ActiveServices services;
  private final PrintSpoolerLink spooler;
  private final Consumer<Runnable> main;
  private final Callbacks callbacks;

  private final List<Runnable> pending = new ArrayList<>();
  /** Null while it is not bound. */
  private Connection connection;
  private IPrintService service;
  private boolean ended;
  private boolean hasJobs, hasDiscovery, looking;
  private final List<PrinterId> tracked = new ArrayList<>();

  PrintServiceLink(ComponentName name, ActiveServices services, PrintSpoolerLink spooler, Consumer<Runnable> main, Callbacks callbacks) {
    this.name = name;
    this.services = services;
    this.spooler = spooler;
    this.main = main;
    this.callbacks = callbacks;
  }

  ComponentName componentName() {
    return name;
  }

  // --- What the print manager asks ------------------------------------------------------------------

  private interface Call {
    void on(IPrintService service) throws RemoteException;
  }

  private void tell(String what, Call call) {
    try {
      call.on(service);
    } catch (RemoteException e) {
      System.err.println("E/RemotePrintService: Error in " + what + ": " + e);
    }
  }

  /** Whether the service is there; if not it is bound, and `again` runs then. */
  private boolean bound(Runnable again) {
    if (service != null) return true;
    if (ended) return false;
    pending.add(again);
    if (connection == null) {
      connection = new Connection();
      if (services.bindService(new Intent().setComponent(name), null, connection, BIND_FLAGS) == 0) died();
    }
    return false;
  }

  void destroy() {
    main.accept(() -> {
      if (service != null) {
        if (looking) handleStopDiscovery();
        if (hasDiscovery) handleDestroySession();
      }
      unbind();
      ended = true;
    });
  }

  void onAllPrintJobsHandled() {
    main.accept(this::handleAllJobsHandled);
  }

  private void handleAllJobsHandled() {
    hasJobs = false;
    if (bound(this::handleAllJobsHandled) && !hasDiscovery) unbind();
  }

  void onRequestCancelPrintJob(PrintJobInfo job) {
    main.accept(() -> handleCancel(job));
  }

  private void handleCancel(PrintJobInfo job) {
    if (bound(() -> handleCancel(job))) tell("requestCancelPrintJob", s -> s.requestCancelPrintJob(job));
  }

  void onPrintJobQueued(PrintJobInfo job) {
    main.accept(() -> handleQueued(job));
  }

  private void handleQueued(PrintJobInfo job) {
    hasJobs = true;
    if (bound(() -> handleQueued(job))) tell("onPrintJobQueued", s -> s.onPrintJobQueued(job));
  }

  void createPrinterDiscoverySession() {
    main.accept(this::handleCreateSession);
  }

  private void handleCreateSession() {
    hasDiscovery = true;
    if (bound(this::handleCreateSession)) tell("createPrinterDiscoverySession", IPrintService::createPrinterDiscoverySession);
  }

  void destroyPrinterDiscoverySession() {
    main.accept(this::handleDestroySession);
  }

  private void handleDestroySession() {
    hasDiscovery = false;
    if (!bound(this::handleDestroySession)) return;
    tell("destroyPrinterDiscoverySession", IPrintService::destroyPrinterDiscoverySession);
    if (!hasJobs) unbind();
  }

  /** `first`: the printers wanted first, or null. */
  void startPrinterDiscovery(List<PrinterId> first) {
    main.accept(() -> handleStartDiscovery(first));
  }

  private void handleStartDiscovery(List<PrinterId> first) {
    looking = true;
    if (bound(() -> handleStartDiscovery(first))) tell("startPrinterDiscovery", s -> s.startPrinterDiscovery(first));
  }

  void stopPrinterDiscovery() {
    main.accept(this::handleStopDiscovery);
  }

  private void handleStopDiscovery() {
    looking = false;
    if (!bound(this::handleStopDiscovery)) return;
    for (PrinterId printer : new ArrayList<>(tracked)) handleStopTracking(printer);
    tell("stopPrinterDiscovery", IPrintService::stopPrinterDiscovery);
  }

  void validatePrinters(List<PrinterId> printers) {
    main.accept(() -> handleValidate(printers));
  }

  private void handleValidate(List<PrinterId> printers) {
    if (bound(() -> handleValidate(printers))) tell("validatePrinters", s -> s.validatePrinters(printers));
  }

  void requestCustomPrinterIcon(PrinterId printer) {
    main.accept(() -> handleRequestIcon(printer));
  }

  private void handleRequestIcon(PrinterId printer) {
    if (bound(() -> handleRequestIcon(printer))) tell("requestCustomPrinterIcon", s -> s.requestCustomPrinterIcon(printer));
  }

  void startPrinterStateTracking(PrinterId printer) {
    main.accept(() -> {
      tracked.add(printer);
      handleStartTracking(printer);
    });
  }

  private void handleStartTracking(PrinterId printer) {
    if (bound(() -> handleStartTracking(printer))) tell("startPrinterStateTracking", s -> s.startPrinterStateTracking(printer));
  }

  void stopPrinterStateTracking(PrinterId printer) {
    main.accept(() -> handleStopTracking(printer));
  }

  private void handleStopTracking(PrinterId printer) {
    if (tracked.remove(printer)) tellStopTracking(printer);
  }

  private void tellStopTracking(PrinterId printer) {
    if (bound(() -> tellStopTracking(printer))) tell("stopPrinterStateTracking", s -> s.stopPrinterStateTracking(printer));
  }

  // --- The binding ----------------------------------------------------------------------------------

  private void unbind() {
    if (connection == null) return;
    pending.clear();
    tracked.clear();
    hasJobs = hasDiscovery = looking = false;
    if (service != null) {
      tell("setClient", s -> s.setClient(null));
      service.asBinder().unlinkToDeath(connection, 0);
      service = null;
    }
    services.unbindService(connection);
    connection = null;
  }

  private void died() {
    if (ended) return;
    unbind();
    ended = true;
    callbacks.onServiceDied(this);
  }

  /** RemoteServiceConnection. */
  private final class Connection extends IServiceConnection.Stub implements IBinder.DeathRecipient {
    @Override
    public void connected(ComponentName component, IBinder binder, IBinderSession session, boolean dead) {
      main.accept(() -> {
        if (connection != this) return;  // no longer wanted
        if (binder == null || dead) {
          died();
          return;
        }
        if (service != null) return;
        service = IPrintService.Stub.asInterface(binder);
        try {
          binder.linkToDeath(this, 0);
          service.setClient(client);
        } catch (RemoteException e) {
          died();
          return;
        }
        while (!pending.isEmpty()) pending.remove(0).run();
        if (!hasDiscovery && !hasJobs) unbind();
      });
    }

    @Override
    public void binderDied() {
      main.accept(() -> {
        if (connection == this) died();
      });
    }
  }

  // --- What the service asks (RemotePrintServiceClient) ----------------------------------------------

  private final IPrintServiceClient.Stub client = new IPrintServiceClient.Stub() {
    @Override
    public List<PrintJobInfo> getPrintJobInfos() {
      return PrintManagerService.asSystem(() -> spooler.getPrintJobInfos(name, STATE_ANY_SCHEDULED, APP_ID_ANY));
    }

    @Override
    public PrintJobInfo getPrintJobInfo(PrintJobId id) {
      return PrintManagerService.asSystem(() -> spooler.getPrintJobInfo(id, APP_ID_ANY));
    }

    @Override
    public boolean setPrintJobState(PrintJobId id, int state, String error) {
      return PrintManagerService.asSystem(() -> spooler.setPrintJobState(id, state, error));
    }

    @Override
    public boolean setPrintJobTag(PrintJobId id, String tag) {
      return PrintManagerService.asSystem(() -> spooler.setPrintJobTag(id, tag));
    }

    @Override
    public void writePrintJobData(ParcelFileDescriptor fd, PrintJobId id) {
      PrintManagerService.asSystem(() -> spooler.writePrintJobData(fd, id));
    }

    @Override
    public void setProgress(PrintJobId id, float progress) {
      PrintManagerService.asSystem(() -> spooler.setProgress(id, progress));
    }

    @Override
    public void setStatus(PrintJobId id, CharSequence status) {
      PrintManagerService.asSystem(() -> spooler.setStatus(id, status));
    }

    @Override
    public void setStatusRes(PrintJobId id, int status, CharSequence packageName) {
      PrintManagerService.asSystem(() -> spooler.setStatus(id, status, packageName));
    }

    @SuppressWarnings("unchecked")
    @Override
    public void onPrintersAdded(ParceledListSlice printers) {
      List<PrinterInfo> added = (List<PrinterInfo>) printers.getList();
      for (PrinterInfo printer : added) checkOwn(printer.getId());
      PrintManagerService.asSystem(() -> callbacks.onPrintersAdded(added));
    }

    @SuppressWarnings("unchecked")
    @Override
    public void onPrintersRemoved(ParceledListSlice printers) {
      List<PrinterId> removed = (List<PrinterId>) printers.getList();
      for (PrinterId printer : removed) checkOwn(printer);
      PrintManagerService.asSystem(() -> callbacks.onPrintersRemoved(removed));
    }

    @Override
    public void onCustomPrinterIconLoaded(PrinterId printer, Icon icon) {
      PrintManagerService.asSystem(() -> callbacks.onCustomPrinterIconLoaded(printer, icon));
    }
  };

  /** throwIfPrinterIdTampered: a service only speaks of its printers. */
  private void checkOwn(PrinterId printer) {
    if (printer == null || !printer.getServiceName().equals(name)) throw new IllegalArgumentException("Invalid printer id: " + printer);
  }
}
