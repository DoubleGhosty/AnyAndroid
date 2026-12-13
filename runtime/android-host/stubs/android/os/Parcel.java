package android.os;

// Declaration of the framework class for javac only (see runtime/android-host/README.md).
public final class Parcel {
  public static Parcel obtain() {
    throw new RuntimeException("stub");
  }
  public int dataSize() {
    throw new RuntimeException("stub");
  }
  public void appendFrom(Parcel parcel, int offset, int length) {
    throw new RuntimeException("stub");
  }
  public void recycle() {
    throw new RuntimeException("stub");
  }
}
