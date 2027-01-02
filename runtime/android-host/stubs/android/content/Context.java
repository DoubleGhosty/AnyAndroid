package android.content;

public abstract class Context {
  public abstract ContentResolver getContentResolver();

  public abstract java.io.File getCacheDir();

  public final String getString(int resId) {
    throw new RuntimeException("stub");
  }
}
