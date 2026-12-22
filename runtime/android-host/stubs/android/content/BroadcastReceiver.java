package android.content;

// Declaration of the framework class for javac only (see runtime/android-host/README.md).
public abstract class BroadcastReceiver {
  public BroadcastReceiver() {}

  public abstract void onReceive(Context context, Intent intent);
}
