package android.os;

public final class Bundle {
  public Bundle() {}

  public String getString(String key) {
    throw new RuntimeException("stub");
  }

  public void putString(String key, String value) {}

  public void putSerializable(String key, java.io.Serializable value) {}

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

  public boolean containsKey(String key) {
    throw new RuntimeException("stub");
  }
}
