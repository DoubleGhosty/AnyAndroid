package android.hardware;

// Declaration of the framework class for javac only (see runtime/android-host/README.md).
public class SensorEvent {
  public final float[] values;
  public Sensor sensor;
  public int accuracy;
  public long timestamp;

  SensorEvent() {
    throw new RuntimeException("stub");
  }
}
