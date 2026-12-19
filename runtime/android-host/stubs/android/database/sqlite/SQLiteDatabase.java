package android.database.sqlite;

import android.content.ContentValues;
import android.database.Cursor;

public final class SQLiteDatabase {
  public interface CursorFactory {}

  public static SQLiteDatabase openOrCreateDatabase(java.io.File file, CursorFactory factory) {
    throw new RuntimeException("stub");
  }

  public void execSQL(String sql) {}

  public void execSQL(String sql, Object[] bindArgs) {}

  public long insert(String table, String nullColumnHack, ContentValues values) {
    throw new RuntimeException("stub");
  }

  public int update(String table, ContentValues values, String whereClause, String[] whereArgs) {
    throw new RuntimeException("stub");
  }

  public int delete(String table, String whereClause, String[] whereArgs) {
    throw new RuntimeException("stub");
  }

  public Cursor rawQuery(String sql, String[] selectionArgs) {
    throw new RuntimeException("stub");
  }

  public void beginTransaction() {}

  public void setTransactionSuccessful() {}

  public void endTransaction() {}

  public int getVersion() {
    throw new RuntimeException("stub");
  }

  public void setVersion(int version) {}

  public boolean enableWriteAheadLogging() {
    throw new RuntimeException("stub");
  }

  public static boolean deleteDatabase(java.io.File file) {
    throw new RuntimeException("stub");
  }

  public void close() {}
}
