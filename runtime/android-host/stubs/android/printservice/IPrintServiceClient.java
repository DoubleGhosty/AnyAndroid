package android.printservice;

import android.content.pm.ParceledListSlice;
import android.graphics.drawable.Icon;
import android.os.Binder;
import android.os.IBinder;
import android.os.IInterface;
import android.os.ParcelFileDescriptor;
import android.print.PrintJobId;
import android.print.PrintJobInfo;
import android.print.PrinterId;
import java.util.List;

public interface IPrintServiceClient extends IInterface {
  List<PrintJobInfo> getPrintJobInfos();

  PrintJobInfo getPrintJobInfo(PrintJobId printJobId);

  boolean setPrintJobState(PrintJobId printJobId, int state, String error);

  boolean setPrintJobTag(PrintJobId printJobId, String tag);

  void writePrintJobData(ParcelFileDescriptor fd, PrintJobId printJobId);

  void setProgress(PrintJobId printJobId, float progress);

  void setStatus(PrintJobId printJobId, CharSequence status);

  void setStatusRes(PrintJobId printJobId, int status, CharSequence appPackageName);

  void onPrintersAdded(ParceledListSlice printers);

  void onPrintersRemoved(ParceledListSlice printerIds);

  void onCustomPrinterIconLoaded(PrinterId printerId, Icon icon);

  abstract class Stub extends Binder implements IPrintServiceClient {
    @Override
    public IBinder asBinder() {
      throw new RuntimeException("stub");
    }
  }
}
