package android.printservice;

import android.print.PrinterId;

public abstract class PrintService extends android.app.Service {
  protected abstract PrinterDiscoverySession onCreatePrinterDiscoverySession();

  protected abstract void onPrintJobQueued(PrintJob printJob);

  protected abstract void onRequestCancelPrintJob(PrintJob printJob);

  public final PrinterId generatePrinterId(String localId) {
    throw new RuntimeException("stub");
  }

  @Override
  public final android.os.IBinder onBind(android.content.Intent intent) {
    throw new RuntimeException("stub");
  }
}
