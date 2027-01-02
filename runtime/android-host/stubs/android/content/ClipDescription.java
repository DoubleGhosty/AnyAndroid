package android.content;

public class ClipDescription {
  public void setTimestamp(long timeStamp) {}

  public static native boolean compareMimeTypes(String concreteType, String desiredType);

  public boolean hasMimeType(String mimeType) {
    throw new RuntimeException("stub");
  }

  public android.os.PersistableBundle getExtras() {
    throw new RuntimeException("stub");
  }

  public void setExtras(android.os.PersistableBundle extras) {}
}
