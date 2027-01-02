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
}
