package android.printservice;

import android.print.PrinterId;
import android.print.PrinterInfo;
import java.util.List;

public abstract class PrinterDiscoverySession {
  public PrinterDiscoverySession() {}

  public final List<PrinterInfo> getPrinters() {
    throw new RuntimeException("stub");
  }

  public final void addPrinters(List<PrinterInfo> printers) {}

  public final void removePrinters(List<PrinterId> printerIds) {}

  public final boolean isDestroyed() {
    throw new RuntimeException("stub");
  }

  public final boolean isPrinterDiscoveryStarted() {
    throw new RuntimeException("stub");
  }

  public abstract void onStartPrinterDiscovery(List<PrinterId> priorityList);

  public abstract void onStopPrinterDiscovery();

  public abstract void onValidatePrinters(List<PrinterId> printerIds);

  public abstract void onStartPrinterStateTracking(PrinterId printerId);

  public abstract void onStopPrinterStateTracking(PrinterId printerId);

  public abstract void onDestroy();
}
