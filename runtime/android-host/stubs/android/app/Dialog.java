package android.app;

// Declaration of the framework class for javac only (see runtime/android-host/README.md).
public class Dialog implements android.content.DialogInterface {
  Dialog() {}

  public void show() {
    throw new RuntimeException("stub");
  }

  public void dismiss() {
    throw new RuntimeException("stub");
  }

  public void setCanceledOnTouchOutside(boolean cancel) {
    throw new RuntimeException("stub");
  }
}
