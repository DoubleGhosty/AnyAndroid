package android.content;

public abstract class Context {
  public abstract ContentResolver getContentResolver();

  public abstract java.io.File getCacheDir();

  public abstract String getPackageName();

  public abstract android.content.res.Resources getResources();

  public final String getString(int resId) {
    throw new RuntimeException("stub");
  }

  public Context createContext(ContextParams contextParams) {
    throw new RuntimeException("stub");
  }
}
