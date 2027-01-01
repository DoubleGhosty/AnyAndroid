package android.hardware;

// Declaration of the framework class for javac only (see runtime/android-host/README.md).
public interface SensorEventListener {
  void onSensorChanged(SensorEvent event);

  void onAccuracyChanged(Sensor sensor, int accuracy);
}
