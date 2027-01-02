package android.database;

// Declaration of the framework class for javac only (see runtime/android-host/README.md).
public abstract class AbstractCursor implements Cursor {
  @Override
  public int getCount() {
    throw new RuntimeException("stub");
  }

  @Override
  public boolean moveToNext() {
    throw new RuntimeException("stub");
  }

  @Override
  public int getType(int columnIndex) {
    throw new RuntimeException("stub");
  }

  @Override
  public String getString(int columnIndex) {
    throw new RuntimeException("stub");
  }

  @Override
  public long getLong(int columnIndex) {
    throw new RuntimeException("stub");
  }

  @Override
  public double getDouble(int columnIndex) {
    throw new RuntimeException("stub");
  }

  @Override
  public byte[] getBlob(int columnIndex) {
    throw new RuntimeException("stub");
  }

  @Override
  public boolean isNull(int columnIndex) {
    throw new RuntimeException("stub");
  }

  @Override
  public void close() {}
}
