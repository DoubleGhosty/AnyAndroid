package android.print;

import android.content.ComponentName;
import android.os.Binder;
import android.os.IBinder;
import android.os.IInterface;

public interface IPrintSpoolerClient extends IInterface {
  void onPrintJobQueued(PrintJobInfo printJob);

  void onAllPrintJobsForServiceHandled(ComponentName printService);

  void onAllPrintJobsHandled();

  void onPrintJobStateChanged(PrintJobInfo printJob);

  abstract class Stub extends Binder implements IPrintSpoolerClient {
    @Override
    public IBinder asBinder() {
      throw new RuntimeException("stub");
    }
  }
}
