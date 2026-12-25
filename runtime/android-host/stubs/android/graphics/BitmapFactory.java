package android.graphics;

// Declaration of the framework class for javac only (see ../../../README.md).
public class BitmapFactory {
  public static class Options {
    public Bitmap inBitmap;
    public int inDensity;
    public boolean inJustDecodeBounds;
    public boolean inMutable;
    public boolean inPremultiplied;
    public int inSampleSize;
    public int inTargetDensity;
    public ColorSpace outColorSpace;
    public Bitmap.Config outConfig;
    public int outHeight;
    public String outMimeType;
    public int outWidth;

    public Options() {}
  }

  public static Bitmap decodeByteArray(byte[] data, int offset, int length, Options opts) {
    throw new RuntimeException("stub");
  }
  public static Bitmap decodeStream(java.io.InputStream is, Rect outPadding, Options opts) {
    throw new RuntimeException("stub");
  }
  public static Bitmap decodeFileDescriptor(java.io.FileDescriptor fd, Rect outPadding, Options opts) {
    throw new RuntimeException("stub");
  }
}
