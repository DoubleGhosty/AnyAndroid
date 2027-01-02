package com.anyandroid.print;

import aa.host.HostPrinters;
import android.os.Handler;
import android.os.Looper;
import android.os.ParcelFileDescriptor;
import android.print.PrintJobId;
import android.print.PrintJobInfo;
import android.printservice.PrintJob;
import android.printservice.PrintService;
import android.printservice.PrinterDiscoverySession;
import android.util.Log;
import java.io.File;
import java.io.FileOutputStream;
import java.io.IOException;
import java.io.InputStream;
import java.util.HashMap;
import java.util.Map;
import java.util.concurrent.ExecutorService;
import java.util.concurrent.Executors;
import java.util.concurrent.atomic.AtomicBoolean;

/** The printers of Windows as a print service: {@link PrinterSession} finds them, and each job goes to its own, one at a time. */
public final class PrinterService extends PrintService {
  private static final String TAG = "PrinterService";
  /** What {@link #print} says of a job that someone wanted stopped before its end. */
  private static final int STOPPED = -1;

  private final Handler main = new Handler(Looper.getMainLooper());
  private final ExecutorService printing = Executors.newSingleThreadExecutor(r -> new Thread(r, "printing"));
  /** The jobs here that are not ended, and whether someone wants them stopped. On the main thread. */
  private final Map<PrintJobId, AtomicBoolean> jobs = new HashMap<>();

  @Override
  protected PrinterDiscoverySession onCreatePrinterDiscoverySession() {
    return new PrinterSession(this, main);
  }

  @Override
  protected void onPrintJobQueued(PrintJob job) {
    // A PrintJob speaks on the main thread only.
    PrintJobInfo info = job.getInfo();
    ParcelFileDescriptor data = job.getDocument().getData();
    if (data == null || !job.start()) {
      job.fail(getString(R.string.print_failed));
      return;
    }
    AtomicBoolean stopped = new AtomicBoolean();
    jobs.put(job.getId(), stopped);
    printing.execute(() -> {
      int error = print(info, data, stopped, done -> main.post(() -> job.setProgress(done)));
      main.post(() -> {
        jobs.remove(job.getId());
        if (error == 0) job.complete();
        else if (error == STOPPED) job.cancel();
        else job.fail(getString(error));
      });
    });
  }

  @Override
  protected void onRequestCancelPrintJob(PrintJob job) {
    AtomicBoolean stopped = jobs.get(job.getId());
    if (stopped != null) stopped.set(true);
    else job.cancel();
  }

  @Override
  public void onDestroy() {
    printing.shutdown();
    super.onDestroy();
  }

  /** 0 once printed, {@link #STOPPED}, or what is wrong, as a string of this application. */
  private int print(PrintJobInfo info, ParcelFileDescriptor data, AtomicBoolean stopped, PagePrinter.Progress progress) {
    File file = new File(getCacheDir(), info.getId().flattenToString() + ".pdf");
    try {
      // A pipe: the pages are read in no order.
      try (InputStream in = new ParcelFileDescriptor.AutoCloseInputStream(data); FileOutputStream out = new FileOutputStream(file)) {
        in.transferTo(out);
      }
      HostPrinters.Ticket ticket = Papers.ticket(info);
      if (ticket == null) return R.string.printer_gone;
      return PagePrinter.print(file, info.getPages(), ticket, stopped, progress) ? 0 : STOPPED;
    } catch (IOException | RuntimeException e) {
      Log.w(TAG, "a document is not printed", e);
      return R.string.print_failed;
    } finally {
      file.delete();
    }
  }
}
