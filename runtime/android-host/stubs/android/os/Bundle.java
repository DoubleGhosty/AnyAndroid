package android.os;

public final class Bundle {
  public Bundle() {}

  public Bundle(Bundle b) {}

  public Object get(String key) {
    throw new RuntimeException("stub");
  }

  public String getString(String key) {
    throw new RuntimeException("stub");
  }

  public void putString(String key, String value) {}

  public Bundle getBundle(String key) {
    throw new RuntimeException("stub");
  }

  public void putBundle(String key, Bundle value) {}

  public void putBinder(String key, IBinder value) {}

  public void putSerializable(String key, java.io.Serializable value) {}

  public java.io.Serializable getSerializable(String key) {
    throw new RuntimeException("stub");
  }

  public boolean hasFileDescriptors() {
    throw new RuntimeException("stub");
  }

  public static Bundle setDefusable(Bundle bundle, boolean defusable) {
    return bundle;
  }

  public int getInt(String key) {
    throw new RuntimeException("stub");
  }

  public java.util.Set<String> keySet() {
    throw new RuntimeException("stub");
  }

  public boolean getBoolean(String key, boolean defaultValue) {
    throw new RuntimeException("stub");
  }

  public int getInt(String key, int defaultValue) {
    throw new RuntimeException("stub");
  }

  public long getLong(String key, long defaultValue) {
    throw new RuntimeException("stub");
  }

  public void putInt(String key, int value) {}

  public void putLong(String key, long value) {}

  public void putBoolean(String key, boolean value) {}

  public void remove(String key) {}

  public boolean containsKey(String key) {
    throw new RuntimeException("stub");
  }

  public java.util.ArrayList<String> getStringArrayList(String key) {
    throw new RuntimeException("stub");
  }

  public void putStringArrayList(String key, java.util.ArrayList<String> value) {}

  public float[] getFloatArray(String key) {
    throw new RuntimeException("stub");
  }

  public void putFloatArray(String key, float[] value) {}
}
