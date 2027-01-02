package android.app;

import android.content.DialogInterface;

// Declaration of the framework class for javac only (see runtime/android-host/README.md).
public class AlertDialog extends Dialog {
  AlertDialog() {}

  public android.widget.Button getButton(int whichButton) {
    throw new RuntimeException("stub");
  }

  public static class Builder {
    public Builder(android.content.Context context, int themeResId) {}

    public android.content.Context getContext() {
      throw new RuntimeException("stub");
    }

    public Builder setTitle(CharSequence title) {
      throw new RuntimeException("stub");
    }

    public Builder setView(android.view.View view) {
      throw new RuntimeException("stub");
    }

    public Builder setNegativeButton(int textId, DialogInterface.OnClickListener listener) {
      throw new RuntimeException("stub");
    }

    public Builder setPositiveButton(CharSequence text, DialogInterface.OnClickListener listener) {
      throw new RuntimeException("stub");
    }

    public Builder setOnCancelListener(DialogInterface.OnCancelListener onCancelListener) {
      throw new RuntimeException("stub");
    }

    public AlertDialog create() {
      throw new RuntimeException("stub");
    }
  }
}
