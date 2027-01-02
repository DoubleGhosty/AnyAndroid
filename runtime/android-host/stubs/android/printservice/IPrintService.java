package android.printservice;

import android.os.Binder;
import android.os.IBinder;
import android.os.IInterface;
import android.os.RemoteException;
import android.print.PrintJobInfo;
import android.print.PrinterId;
import java.util.List;

public interface IPrintService extends IInterface {
  void setClient(IPrintServiceClient client) throws RemoteException;

  void requestCancelPrintJob(PrintJobInfo printJobInfo) throws RemoteException;

  void onPrintJobQueued(PrintJobInfo printJobInfo) throws RemoteException;

  void createPrinterDiscoverySession() throws RemoteException;

  void startPrinterDiscovery(List<PrinterId> priorityList) throws RemoteException;

  void stopPrinterDiscovery() throws RemoteException;

  void validatePrinters(List<PrinterId> printerIds) throws RemoteException;

  void startPrinterStateTracking(PrinterId printerId) throws RemoteException;

  void requestCustomPrinterIcon(PrinterId printerId) throws RemoteException;

  void stopPrinterStateTracking(PrinterId printerId) throws RemoteException;

  void destroyPrinterDiscoverySession() throws RemoteException;

  abstract class Stub extends Binder implements IPrintService {
    public static IPrintService asInterface(IBinder obj) {
      throw new RuntimeException("stub");
    }

    @Override
    public IBinder asBinder() {
      throw new RuntimeException("stub");
    }
  }
}
