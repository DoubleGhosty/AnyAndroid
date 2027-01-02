package android.graphics.pdf;

import android.graphics.Matrix;
import android.graphics.Point;
import android.graphics.Rect;
import android.os.ParcelFileDescriptor;
import java.io.IOException;

// Declaration of the framework class for javac only (see runtime/android-host/README.md).
public final class PdfEditor {
  public PdfEditor(ParcelFileDescriptor input) throws IOException {}

  public int getPageCount() {
    throw new RuntimeException("stub");
  }

  public void removePage(int pageIndex) {}

  public void setTransformAndClip(int pageIndex, Matrix transform, Rect clip) {}

  public void getPageSize(int pageIndex, Point outSize) {}

  public boolean getPageMediaBox(int pageIndex, Rect outMediaBox) {
    throw new RuntimeException("stub");
  }

  public void setPageMediaBox(int pageIndex, Rect mediaBox) {}

  public boolean getPageCropBox(int pageIndex, Rect outCropBox) {
    throw new RuntimeException("stub");
  }

  public void setPageCropBox(int pageIndex, Rect cropBox) {}

  public boolean shouldScaleForPrinting() {
    throw new RuntimeException("stub");
  }

  public void write(ParcelFileDescriptor output) throws IOException {}

  public void close() {}
}
