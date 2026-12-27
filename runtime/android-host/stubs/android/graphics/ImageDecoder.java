package android.graphics;

// Declaration of the framework class for javac only (see ../../../README.md).
public final class ImageDecoder implements AutoCloseable {
  public abstract static class Source {}

  public static class ImageInfo {
    public android.util.Size getSize() {
      throw new RuntimeException("stub");
    }
    public boolean isAnimated() {
      throw new RuntimeException("stub");
    }
    public String getMimeType() {
      throw new RuntimeException("stub");
    }
  }

  public static final class DecodeException extends java.io.IOException {
    DecodeException() {}
    public int getError() {
      throw new RuntimeException("stub");
    }
  }

  public interface OnPartialImageListener {
    boolean onPartialImage(DecodeException exception);
  }

  public interface OnHeaderDecodedListener {
    void onHeaderDecoded(ImageDecoder decoder, ImageInfo info, Source source);
  }

  public static Source createSource(byte[] data) {
    throw new RuntimeException("stub");
  }
  public static Source createSource(java.io.File file) {
    throw new RuntimeException("stub");
  }
  public static Bitmap decodeBitmap(Source src) throws java.io.IOException {
    throw new RuntimeException("stub");
  }
  public static Bitmap decodeBitmap(Source src, OnHeaderDecodedListener listener)
      throws java.io.IOException {
    throw new RuntimeException("stub");
  }
  public static android.graphics.drawable.Drawable decodeDrawable(Source src) throws java.io.IOException {
    throw new RuntimeException("stub");
  }
  public static android.graphics.drawable.Drawable decodeDrawable(Source src, OnHeaderDecodedListener listener)
      throws java.io.IOException {
    throw new RuntimeException("stub");
  }
  public void setTargetSize(int width, int height) {
    throw new RuntimeException("stub");
  }
  public void setTargetSampleSize(int sampleSize) {
    throw new RuntimeException("stub");
  }
  public void setCrop(Rect subset) {
    throw new RuntimeException("stub");
  }
  public void setMutableRequired(boolean mutable) {
    throw new RuntimeException("stub");
  }
  public void setUnpremultipliedRequired(boolean unpremultipliedRequired) {
    throw new RuntimeException("stub");
  }
  public void setAllocationLimit(long maxSizeBytes) {
    throw new RuntimeException("stub");
  }
  public void setOnPartialImageListener(OnPartialImageListener listener) {
    throw new RuntimeException("stub");
  }
  public void setPostProcessor(PostProcessor postProcessor) {
    throw new RuntimeException("stub");
  }
  @Override
  public void close() {
    throw new RuntimeException("stub");
  }
}
