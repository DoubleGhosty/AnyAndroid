package android.print;

import android.content.ComponentName;
import android.graphics.drawable.Icon;
import android.os.Binder;
import android.os.Bundle;
import android.os.IBinder;
import android.os.IInterface;
import android.printservice.PrintServiceInfo;
import android.printservice.recommendation.IRecommendationsChangeListener;
import android.printservice.recommendation.RecommendationInfo;
import java.util.List;

public interface IPrintManager extends IInterface {
  List<PrintJobInfo> getPrintJobInfos(int appId, int userId);

  PrintJobInfo getPrintJobInfo(PrintJobId printJobId, int appId, int userId);

  Bundle print(String printJobName, IPrintDocumentAdapter printAdapter, PrintAttributes attributes, String packageName, int appId,
      int userId);

  void cancelPrintJob(PrintJobId printJobId, int appId, int userId);

  void restartPrintJob(PrintJobId printJobId, int appId, int userId);

  void addPrintJobStateChangeListener(IPrintJobStateChangeListener listener, int appId, int userId);

  void removePrintJobStateChangeListener(IPrintJobStateChangeListener listener, int userId);

  void addPrintServicesChangeListener(IPrintServicesChangeListener listener, int userId);

  void removePrintServicesChangeListener(IPrintServicesChangeListener listener, int userId);

  List<PrintServiceInfo> getPrintServices(int selectionFlags, int userId);

  void setPrintServiceEnabled(ComponentName service, boolean isEnabled, int userId);

  boolean isPrintServiceEnabled(ComponentName service, int userId);

  void addPrintServiceRecommendationsChangeListener(IRecommendationsChangeListener listener, int userId);

  void removePrintServiceRecommendationsChangeListener(IRecommendationsChangeListener listener, int userId);

  List<RecommendationInfo> getPrintServiceRecommendations(int userId);

  void createPrinterDiscoverySession(IPrinterDiscoveryObserver observer, int userId);

  void startPrinterDiscovery(IPrinterDiscoveryObserver observer, List<PrinterId> priorityList, int userId);

  void stopPrinterDiscovery(IPrinterDiscoveryObserver observer, int userId);

  void validatePrinters(List<PrinterId> printerIds, int userId);

  void startPrinterStateTracking(PrinterId printerId, int userId);

  Icon getCustomPrinterIcon(PrinterId printerId, int userId);

  void stopPrinterStateTracking(PrinterId printerId, int userId);

  void destroyPrinterDiscoverySession(IPrinterDiscoveryObserver observer, int userId);

  boolean getBindInstantServiceAllowed(int userId);

  void setBindInstantServiceAllowed(int userId, boolean allowed);

  abstract class Stub extends Binder implements IPrintManager {
    @Override
    public IBinder asBinder() {
      throw new RuntimeException("stub");
    }
  }
}
