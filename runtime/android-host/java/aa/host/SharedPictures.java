package aa.host;

import android.content.ContentProvider;
import android.content.ContentValues;
import android.content.Context;
import android.database.Cursor;
import android.database.MatrixCursor;
import android.net.Uri;
import android.os.ParcelFileDescriptor;
import java.io.File;
import java.io.FileNotFoundException;

/** The pictures of share-demo, by the name of their file, as FileProvider gives those of an application. */
public final class SharedPictures extends ContentProvider {
  private static File directory;

  @Override
  public boolean onCreate() {
    directory = (File) Reflect.call((Context) Reflect.call(this, "getContext"), "getFilesDir");
    return true;
  }

  private static File file(Uri uri) {
    return new File(directory, new File((String) Reflect.call(uri, "getPath")).getName());
  }

  @Override
  public String getType(Uri uri) {
    return "image/png";
  }

  @Override
  public ParcelFileDescriptor openFile(Uri uri, String mode) throws FileNotFoundException {
    return ParcelFileDescriptor.open(file(uri), 0x10000000 /* MODE_READ_ONLY */);
  }

  @Override
  public Cursor query(Uri uri, String[] projection, String selection, String[] selectionArgs, String sortOrder) {
    MatrixCursor row = new MatrixCursor(new String[] {"_display_name", "_size"}, 1);
    row.addRow(new Object[] {file(uri).getName(), file(uri).length()});
    return row;
  }

  @Override
  public Uri insert(Uri uri, ContentValues values) {
    throw new UnsupportedOperationException();
  }

  @Override
  public int delete(Uri uri, String selection, String[] selectionArgs) {
    throw new UnsupportedOperationException();
  }

  @Override
  public int update(Uri uri, ContentValues values, String selection, String[] selectionArgs) {
    throw new UnsupportedOperationException();
  }
}
