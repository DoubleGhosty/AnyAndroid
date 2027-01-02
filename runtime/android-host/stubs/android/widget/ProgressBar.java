package android.widget;

import android.content.Context;
import android.util.AttributeSet;
import android.view.View;

// Declaration of the framework class for javac only (see runtime/android-host/README.md).
public class ProgressBar extends View {
  public ProgressBar(Context context, AttributeSet attrs, int defStyleAttr) {
    super(context);
  }

  public synchronized void setMax(int max) {
    throw new RuntimeException("stub");
  }

  public synchronized void setProgress(int progress) {
    throw new RuntimeException("stub");
  }
}
