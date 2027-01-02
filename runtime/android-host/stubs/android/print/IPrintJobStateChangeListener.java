package android.print;

import android.os.IInterface;
import android.os.RemoteException;

public interface IPrintJobStateChangeListener extends IInterface {
  void onPrintJobStateChanged(PrintJobId printJobId) throws RemoteException;
}
