package android.hardware;

// Declaration of the framework class for javac only (see runtime/android-host/README.md).
public interface SensorEventListener2 extends SensorEventListener {
  void onFlushCompleted(Sensor sensor);
}
