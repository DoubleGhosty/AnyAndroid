package android.content;

public class ContextWrapper extends Context {
  @Override
  public native ContentResolver getContentResolver();

  @Override
  public native java.io.File getCacheDir();

  @Override
  public native String getPackageName();

  @Override
  public native android.content.res.Resources getResources();

  @Override
  public Context createContext(ContextParams contextParams) {
    throw new RuntimeException("stub");
  }
}
