package android.content;

// Declaration of the framework class for javac only (see runtime/android-host/README.md).
public interface DialogInterface {
  int BUTTON_POSITIVE = integer();

  /** Not a constant javac could copy into the host code. */
  private static int integer() {
    throw new RuntimeException("stub");
  }

  interface OnClickListener {
    void onClick(DialogInterface dialog, int which);
  }

  interface OnCancelListener {
    void onCancel(DialogInterface dialog);
  }
}
