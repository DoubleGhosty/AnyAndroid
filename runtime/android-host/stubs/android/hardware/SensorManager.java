package android.hardware;

import android.os.Handler;
import java.util.List;

// Declaration of the framework class for javac only (see runtime/android-host/README.md).
public abstract class SensorManager {
  SensorManager() {
    throw new RuntimeException("stub");
  }

  public List<Sensor> getSensorList(int type) {
    throw new RuntimeException("stub");
  }

  public Sensor getDefaultSensor(int type) {
    throw new RuntimeException("stub");
  }

  public boolean registerListener(SensorEventListener listener, Sensor sensor, int samplingPeriodUs, Handler handler) {
    throw new RuntimeException("stub");
  }

  public boolean flush(SensorEventListener listener) {
    throw new RuntimeException("stub");
  }

  public void unregisterListener(SensorEventListener listener) {
    throw new RuntimeException("stub");
  }
}
