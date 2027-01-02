package android.print;

import android.content.ComponentName;
import android.graphics.drawable.Icon;
import android.os.Binder;
import android.os.IBinder;
import android.os.IInterface;
import android.os.ParcelFileDescriptor;
import android.os.RemoteException;
import java.util.List;

public interface IPrintSpooler extends IInterface {
  void removeObsoletePrintJobs() throws RemoteException;

  void getPrintJobInfos(IPrintSpoolerCallbacks callback, ComponentName componentName, int state, int appId, int sequence)
      throws RemoteException;

  void getPrintJobInfo(PrintJobId printJobId, IPrintSpoolerCallbacks callback, int appId, int sequence) throws RemoteException;

  void setPrintJobState(PrintJobId printJobId, int status, String stateReason, IPrintSpoolerCallbacks callback, int sequence)
      throws RemoteException;

  void setProgress(PrintJobId printJobId, float progress) throws RemoteException;

  void setStatus(PrintJobId printJobId, CharSequence status) throws RemoteException;

  void setStatusRes(PrintJobId printJobId, int status, CharSequence appPackageName) throws RemoteException;

  void onCustomPrinterIconLoaded(PrinterId printerId, Icon icon, IPrintSpoolerCallbacks callbacks, int sequence)
      throws RemoteException;

  void getCustomPrinterIcon(PrinterId printerId, IPrintSpoolerCallbacks callbacks, int sequence) throws RemoteException;

  void clearCustomPrinterIconCache(IPrintSpoolerCallbacks callbacks, int sequence) throws RemoteException;

  void setPrintJobTag(PrintJobId printJobId, String tag, IPrintSpoolerCallbacks callback, int sequence) throws RemoteException;

  void writePrintJobData(ParcelFileDescriptor fd, PrintJobId printJobId) throws RemoteException;

  void setClient(IPrintSpoolerClient client) throws RemoteException;

  void setPrintJobCancelling(PrintJobId printJobId, boolean cancelling) throws RemoteException;

  void pruneApprovedPrintServices(List<ComponentName> servicesToKeep) throws RemoteException;

  abstract class Stub extends Binder implements IPrintSpooler {
    public static IPrintSpooler asInterface(IBinder obj) {
      throw new RuntimeException("stub");
    }

    @Override
    public IBinder asBinder() {
      throw new RuntimeException("stub");
    }
  }
}
