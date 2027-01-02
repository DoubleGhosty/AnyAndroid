package android.app;

import android.content.ContextWrapper;

public class Activity extends ContextWrapper {
  protected void onCreate(android.os.Bundle savedInstanceState) {}

  public android.content.Intent getIntent() {
    throw new RuntimeException("stub");
  }

  public final void setResult(int resultCode, android.content.Intent data) {}

  public void finish() {}

  public void startActivityForResult(android.content.Intent intent, int requestCode) {}

  public void setTheme(int resid) {}

  public String getLocalClassName() {
    return null;
  }

  public static final int RESULT_CANCELED = integer();

  public static final int RESULT_OK = integer();

  /** Not a constant javac could copy into the host code. */
  private static int integer() {
    throw new RuntimeException("stub");
  }

  public String getCallingPackage() {
    throw new RuntimeException("stub");
  }

  protected void onStop() {}

  protected void onDestroy() {}

  public boolean isFinishing() {
    throw new RuntimeException("stub");
  }
}
