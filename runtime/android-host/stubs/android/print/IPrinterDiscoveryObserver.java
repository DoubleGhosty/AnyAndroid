package android.print;

import android.content.pm.ParceledListSlice;
import android.os.IInterface;
import android.os.RemoteException;

public interface IPrinterDiscoveryObserver extends IInterface {
  void onPrintersAdded(ParceledListSlice printers) throws RemoteException;

  void onPrintersRemoved(ParceledListSlice printerIds) throws RemoteException;
}
