package android.widget;

import android.content.Context;
import android.view.View;

// Declaration of the framework class for javac only (see runtime/android-host/README.md).
public class TextView extends View {
  public TextView(Context context) {
    super(context);
  }

  public final void setText(CharSequence text) {
    throw new RuntimeException("stub");
  }

  public void setTextSize(float size) {
    throw new RuntimeException("stub");
  }
}
