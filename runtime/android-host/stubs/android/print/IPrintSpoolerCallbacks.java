package android.print;

import android.graphics.drawable.Icon;
import android.os.Binder;
import android.os.IBinder;
import android.os.IInterface;
import java.util.List;

public interface IPrintSpoolerCallbacks extends IInterface {
  void onGetPrintJobInfosResult(List<PrintJobInfo> printJob, int sequence);

  void onCancelPrintJobResult(boolean canceled, int sequence);

  void onSetPrintJobStateResult(boolean success, int sequence);

  void onSetPrintJobTagResult(boolean success, int sequence);

  void onGetPrintJobInfoResult(PrintJobInfo printJob, int sequence);

  void onGetCustomPrinterIconResult(Icon icon, int sequence);

  void onCustomPrinterIconCached(int sequence);

  void customPrinterIconCacheCleared(int sequence);

  abstract class Stub extends Binder implements IPrintSpoolerCallbacks {
    @Override
    public IBinder asBinder() {
      throw new RuntimeException("stub");
    }
  }
}
