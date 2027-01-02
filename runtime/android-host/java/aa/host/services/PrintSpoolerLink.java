package aa.host.services;

import android.app.IBinderSession;
import android.app.IServiceConnection;
import android.content.ComponentName;
import android.content.Intent;
import android.graphics.drawable.Icon;
import android.os.IBinder;
import android.os.ParcelFileDescriptor;
import android.os.RemoteException;
import android.print.IPrintSpooler;
import android.print.IPrintSpoolerCallbacks;
import android.print.IPrintSpoolerClient;
import android.print.PrintJobId;
import android.print.PrintJobInfo;
import android.print.PrinterId;
import java.util.List;

/**
 * RemotePrintSpooler (android-17.0.0_r1): the print spooler, the image's own application, which keeps the jobs and shows the print
 * dialog. It is bound when needed and until it has nothing left to do. Its calls wait for an answer: never from the thread
 * that {@link PrintManagerService} posts to.
 */
final class PrintSpoolerLink extends IServiceConnection.Stub {
  interface Callbacks {
    void onPrintJobQueued(PrintJobInfo job);

    void onAllPrintJobsForServiceHandled(ComponentName service);

    void onPrintJobStateChanged(PrintJobInfo job);
  }

  static final String PACKAGE = "com.android.printspooler";

  /** Context.BIND_AUTO_CREATE, BIND_FOREGROUND_SERVICE. */
  private static final long BIND_FLAGS = 0x1 | 0x4000000;

  /** Longer than BIND_SPOOLER_SERVICE_TIMEOUT and TimedRemoteCaller's (10 s and 5 s): the code is interpreted here. */
  private static final long BIND_TIMEOUT_MS = 60_000, CALL_TIMEOUT_MS = 30_000;

  private final ActiveServices services;
  private final Callbacks callbacks;

  private IPrintSpooler spooler;
  private boolean bound;
  /** Calls under way, during which it is not unbound (mCanUnbind). */
  private int calls;
  private boolean unbindAfterCalls;

  PrintSpoolerLink(ActiveServices services, Callbacks callbacks) {
    this.services = services;
    this.callbacks = callbacks;
  }

  // --- Calls ----------------------------------------------------------------------------------------

  /** TimedRemoteCaller: what the spooler answers to one call. */
  private static final class Answer extends IPrintSpoolerCallbacks.Stub {
    private boolean there;
    private Object value;

    private synchronized void set(Object v) {
      there = true;
      value = v;
      notifyAll();
    }

    synchronized Object await() throws InterruptedException, RemoteException {
      long end = System.nanoTime() / 1_000_000 + CALL_TIMEOUT_MS;
      while (!there) {
        long left = end - System.nanoTime() / 1_000_000;
        if (left <= 0) throw new RemoteException("no answer");
        wait(left);
      }
      return value;
    }

    @Override
    public void onGetPrintJobInfosResult(List<PrintJobInfo> jobs, int sequence) {
      set(jobs);
    }

    @Override
    public void onCancelPrintJobResult(boolean canceled, int sequence) {
      set(canceled);
    }

    @Override
    public void onSetPrintJobStateResult(boolean success, int sequence) {
      set(success);
    }

    @Override
    public void onSetPrintJobTagResult(boolean success, int sequence) {
      set(success);
    }

    @Override
    public void onGetPrintJobInfoResult(PrintJobInfo job, int sequence) {
      set(job);
    }

    @Override
    public void onGetCustomPrinterIconResult(Icon icon, int sequence) {
      set(icon);
    }

    @Override
    public void onCustomPrinterIconCached(int sequence) {
      set(null);
    }

    @Override
    public void customPrinterIconCacheCleared(int sequence) {
      set(null);
    }
  }

  private interface Call {
    void on(IPrintSpooler spooler, Answer answer) throws RemoteException;
  }

  /** The answer to a call, null without one. */
  private Object ask(String what, Call call) {
    return run(what, call, true);
  }

  private void tell(String what, Call call) {
    run(what, call, false);
  }

  private Object run(String what, Call call, boolean answered) {
    synchronized (this) {
      calls++;
    }
    try {
      Answer answer = answered ? new Answer() : null;
      call.on(instance(), answer);
      return answered ? answer.await() : null;
    } catch (RemoteException | InterruptedException e) {
      System.err.println("E/RemotePrintSpooler: Error in " + what + ": " + e);
      return null;
    } finally {
      synchronized (this) {
        if (--calls == 0 && unbindAfterCalls) unbind();
      }
    }
  }

  @SuppressWarnings("unchecked")
  List<PrintJobInfo> getPrintJobInfos(ComponentName service, int state, int appId) {
    return (List<PrintJobInfo>) ask("getPrintJobInfos", (s, a) -> s.getPrintJobInfos(a, service, state, appId, 0));
  }

  PrintJobInfo getPrintJobInfo(PrintJobId id, int appId) {
    return (PrintJobInfo) ask("getPrintJobInfo", (s, a) -> s.getPrintJobInfo(id, a, appId, 0));
  }

  boolean setPrintJobState(PrintJobId id, int state, String error) {
    return Boolean.TRUE.equals(ask("setPrintJobState", (s, a) -> s.setPrintJobState(id, state, error, a, 0)));
  }

  boolean setPrintJobTag(PrintJobId id, String tag) {
    return Boolean.TRUE.equals(ask("setPrintJobTag", (s, a) -> s.setPrintJobTag(id, tag, a, 0)));
  }

  void onCustomPrinterIconLoaded(PrinterId id, Icon icon) {
    ask("onCustomPrinterIconLoaded", (s, a) -> s.onCustomPrinterIconLoaded(id, icon, a, 0));
  }

  Icon getCustomPrinterIcon(PrinterId id) {
    return (Icon) ask("getCustomPrinterIcon", (s, a) -> s.getCustomPrinterIcon(id, a, 0));
  }

  void clearCustomPrinterIconCache() {
    ask("clearCustomPrinterIconCache", (s, a) -> s.clearCustomPrinterIconCache(a, 0));
  }

  void setProgress(PrintJobId id, float progress) {
    tell("setProgress", (s, a) -> s.setProgress(id, progress));
  }

  void setStatus(PrintJobId id, CharSequence status) {
    tell("setStatus", (s, a) -> s.setStatus(id, status));
  }

  void setStatus(PrintJobId id, int status, CharSequence packageName) {
    tell("setStatusRes", (s, a) -> s.setStatusRes(id, status, packageName));
  }

  void setPrintJobCancelling(PrintJobId id, boolean cancelling) {
    tell("setPrintJobCancelling", (s, a) -> s.setPrintJobCancelling(id, cancelling));
  }

  void pruneApprovedPrintServices(List<ComponentName> keep) {
    tell("pruneApprovedPrintServices", (s, a) -> s.pruneApprovedPrintServices(keep));
  }

  void removeObsoletePrintJobs() {
    tell("removeObsoletePrintJobs", (s, a) -> s.removeObsoletePrintJobs());
  }

  /** The document goes into `fd`, which is closed here: the spooler has its own. */
  void writePrintJobData(ParcelFileDescriptor fd, PrintJobId id) {
    tell("writePrintJobData", (s, a) -> s.writePrintJobData(fd, id));
    try {
      fd.close();
    } catch (java.io.IOException e) {
      // closeQuietly
    }
  }

  // --- The binding ----------------------------------------------------------------------------------

  /** getRemoteInstanceLazy. */
  private synchronized IPrintSpooler instance() throws InterruptedException, RemoteException {
    if (!bound) {
      Intent intent = new Intent().setComponent(new ComponentName(PACKAGE, PACKAGE + ".model.PrintSpoolerService"));
      bound = services.bindService(intent, null, this, BIND_FLAGS) != 0;
      if (!bound) throw new RemoteException("no print spooler");
    }
    long end = System.nanoTime() / 1_000_000 + BIND_TIMEOUT_MS;
    while (spooler == null) {
      long left = end - System.nanoTime() / 1_000_000;
      if (left <= 0) throw new RemoteException("Cannot get spooler!");
      wait(left);
    }
    return spooler;
  }

  @Override
  public synchronized void connected(ComponentName name, IBinder service, IBinderSession session, boolean dead) {
    spooler = null;  // it has died: the system starts it again, or not (dead)
    if (dead && bound) {
      bound = false;
      services.unbindService(this);
    }
    if (service == null || dead || !bound) return;
    spooler = IPrintSpooler.Stub.asInterface(service);
    try {
      spooler.setClient(client);
    } catch (RemoteException e) {
      System.err.println("D/RemotePrintSpooler: Error setting print spooler client: " + e);
    }
    notifyAll();
  }

  private void unbind() {
    unbindAfterCalls = false;
    if (!bound) return;
    try {
      if (spooler != null) spooler.setClient(null);
    } catch (RemoteException e) {
      // it has died
    }
    spooler = null;
    bound = false;
    services.unbindService(this);
  }

  /** PrintSpoolerClient. */
  private final IPrintSpoolerClient.Stub client = new IPrintSpoolerClient.Stub() {
    @Override
    public void onPrintJobQueued(PrintJobInfo job) {
      PrintManagerService.asSystem(() -> callbacks.onPrintJobQueued(job));
    }

    @Override
    public void onAllPrintJobsForServiceHandled(ComponentName service) {
      PrintManagerService.asSystem(() -> callbacks.onAllPrintJobsForServiceHandled(service));
    }

    @Override
    public void onAllPrintJobsHandled() {
      PrintManagerService.asSystem(() -> {
        synchronized (PrintSpoolerLink.this) {
          unbindAfterCalls = true;
          if (calls == 0) unbind();
        }
      });
    }

    @Override
    public void onPrintJobStateChanged(PrintJobInfo job) {
      PrintManagerService.asSystem(() -> callbacks.onPrintJobStateChanged(job));
    }
  };
}
