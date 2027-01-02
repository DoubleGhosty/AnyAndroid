package android.content;

public class ContextWrapper extends Context {
  @Override
  public native ContentResolver getContentResolver();

  @Override
  public native java.io.File getCacheDir();
}
