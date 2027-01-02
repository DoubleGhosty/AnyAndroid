package com.anyandroid.print;

import aa.host.HostPrinters;
import android.os.Handler;
import android.print.PrinterId;
import android.print.PrinterInfo;
import android.printservice.PrintService;
import android.printservice.PrinterDiscoverySession;
import java.util.ArrayList;
import java.util.HashMap;
import java.util.List;
import java.util.Map;
import java.util.concurrent.ExecutorService;
import java.util.concurrent.Executors;

/**
 * Looks for the printers of Windows while someone chooses one: their names, again every few seconds, then what the one chosen can
 * do, which its driver says in its own time.
 */
final class PrinterSession extends PrinterDiscoverySession {
  private static final long AGAIN_MS = 3000;

  private final PrintService service;
  private final Handler main;
  private final ExecutorService asking = Executors.newSingleThreadExecutor(r -> new Thread(r, "printers"));
  private final Runnable look = this::look;
  /** What is known of those of which someone asked. */
  private final Map<PrinterId, PrinterInfo> known = new HashMap<>();

  PrinterSession(PrintService service, Handler main) {
    this.service = service;
    this.main = main;
  }

  private void look() {
    asking.execute(() -> {
      HostPrinters.Printer[] found = HostPrinters.list();
      main.post(() -> {
        if (isDestroyed() || !isPrinterDiscoveryStarted()) return;
        show(found);
        main.postDelayed(look, AGAIN_MS);
      });
    });
  }

  private void show(HostPrinters.Printer[] found) {
    List<PrinterInfo> here = new ArrayList<>();
    List<PrinterId> gone = new ArrayList<>();
    for (PrinterInfo p : getPrinters()) gone.add(p.getId());
    for (HostPrinters.Printer p : found) {
      PrinterId id = service.generatePrinterId(p.name);
      gone.remove(id);
      PrinterInfo info = known.get(id);
      if (info == null) info = new PrinterInfo.Builder(id, p.name, PrinterInfo.STATUS_IDLE).build();
      here.add(p.isDefault ? 0 : here.size(), info);
    }
    addPrinters(here);
    if (!gone.isEmpty()) removePrinters(gone);
  }

  private void ask(PrinterId id) {
    asking.execute(() -> {
      HostPrinters.Details details = HostPrinters.describe(id.getLocalId());
      main.post(() -> {
        if (isDestroyed()) return;
        PrinterInfo.Builder info = new PrinterInfo.Builder(id, id.getLocalId(), details == null ? PrinterInfo.STATUS_UNAVAILABLE : details.state);
        if (details != null) info.setDescription(details.description).setCapabilities(Papers.capabilities(id, details));
        known.put(id, info.build());
        addPrinters(List.of(known.get(id)));
      });
    });
  }

  @Override
  public void onStartPrinterDiscovery(List<PrinterId> first) {
    main.removeCallbacks(look);
    look();
  }

  @Override
  public void onStopPrinterDiscovery() {
    main.removeCallbacks(look);
  }

  @Override
  public void onValidatePrinters(List<PrinterId> printers) {
    for (PrinterId id : printers) ask(id);
  }

  @Override
  public void onStartPrinterStateTracking(PrinterId id) {
    ask(id);
  }

  @Override
  public void onStopPrinterStateTracking(PrinterId id) {}

  @Override
  public void onDestroy() {
    main.removeCallbacks(look);
    asking.shutdown();
  }
}
