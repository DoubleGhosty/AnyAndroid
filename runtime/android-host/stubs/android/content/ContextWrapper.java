package android.content;

public class ContextWrapper extends Context {
  @Override
  public native ContentResolver getContentResolver();
}
