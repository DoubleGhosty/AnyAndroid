package android.graphics.pdf;

// Declaration of the framework class for javac only (see runtime/android-host/README.md).
public final class PdfRenderer implements AutoCloseable {
  public PdfRenderer(android.os.ParcelFileDescriptor input) throws java.io.IOException {}
  public native int getPageCount();
  public native Page openPage(int index);
  public native boolean shouldScaleForPrinting();
  public native int getPdfFormType();
  public native void write(android.os.ParcelFileDescriptor destination, boolean removePasswordProtection) throws java.io.IOException;
  @Override
  public native void close();

  public final class Page implements AutoCloseable {
    private Page() {}
    public native int getIndex();
    public native int getWidth();
    public native int getHeight();
    public native void render(android.graphics.Bitmap destination, android.graphics.Rect destClip, android.graphics.Matrix transform,
        int renderMode);
    public native java.util.List<android.graphics.pdf.content.PdfPageTextContent> getTextContents();
    public native java.util.List<android.graphics.pdf.content.PdfPageLinkContent> getLinkContents();
    public native java.util.List<android.graphics.pdf.models.PageMatchBounds> searchText(String query);
    public native java.util.List<android.graphics.pdf.models.FormWidgetInfo> getFormWidgetInfos();
    public native java.util.List<android.graphics.Rect> applyEdit(android.graphics.pdf.models.FormEditRecord editRecord);
    @Override
    public native void close();
  }
}
