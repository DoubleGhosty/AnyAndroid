package android.graphics.drawable;

// Declaration of the framework class for javac only (see runtime/android-host/README.md).
public interface Animatable {
  void start();
  void stop();
  boolean isRunning();
}
