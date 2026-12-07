package android.database;

public interface Cursor extends java.io.Closeable {
  int getCount();
  boolean moveToNext();
  int getType(int columnIndex);
  String getString(int columnIndex);
  long getLong(int columnIndex);
  double getDouble(int columnIndex);
  byte[] getBlob(int columnIndex);
  boolean isNull(int columnIndex);
  @Override
  void close();
}
