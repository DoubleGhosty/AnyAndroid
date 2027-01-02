package android.print;

import android.os.IInterface;
import android.os.RemoteException;

public interface IPrintServicesChangeListener extends IInterface {
  void onPrintServicesChanged() throws RemoteException;
}
