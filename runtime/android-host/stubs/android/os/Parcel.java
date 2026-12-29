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
  public void writeInt(int value) {
    throw new RuntimeException("stub");
  }
  public int readInt() {
    throw new RuntimeException("stub");
  }
  public void writeStrongBinder(IBinder binder) {
    throw new RuntimeException("stub");
  }
  public IBinder readStrongBinder() {
    throw new RuntimeException("stub");
  }
  public int dataPosition() {
    throw new RuntimeException("stub");
  }
  public void enforceInterface(String interfaceName) {
    throw new RuntimeException("stub");
  }
  public void writeInterfaceToken(String interfaceName) {
    throw new RuntimeException("stub");
  }
  public void writeNoException() {
    throw new RuntimeException("stub");
  }
  public void readException() {
    throw new RuntimeException("stub");
  }
  public void writeBundle(Bundle val) {
    throw new RuntimeException("stub");
  }
  public void setDataPosition(int position) {
    throw new RuntimeException("stub");
  }
  public boolean hasFileDescriptors() {
    throw new RuntimeException("stub");
  }
  public byte[] marshall() {
    throw new RuntimeException("stub");
  }
  public void unmarshall(byte[] data, int offset, int length) {
    throw new RuntimeException("stub");
  }
  public void writeString(String value) {
    throw new RuntimeException("stub");
  }
  public String readString() {
    throw new RuntimeException("stub");
  }
  public void writeLong(long value) {
    throw new RuntimeException("stub");
  }
  public long readLong() {
    throw new RuntimeException("stub");
  }
  public void recycle() {
    throw new RuntimeException("stub");
  }
}
