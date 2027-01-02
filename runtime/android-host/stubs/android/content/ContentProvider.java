package android.content;

import android.database.Cursor;
import android.net.Uri;
import android.os.Bundle;

public abstract class ContentProvider {
  public ContentProvider() {}

  public static int getUserIdFromUri(Uri uri, int defaultUserId) {
    throw new RuntimeException("stub");
  }

  public static Uri getUriWithoutUserId(Uri uri) {
    throw new RuntimeException("stub");
  }

  public static Uri maybeAddUserId(Uri uri, int userId) {
    throw new RuntimeException("stub");
  }

  public void attachInfo(Context context, android.content.pm.ProviderInfo info) {}

  public IContentProvider getIContentProvider() {
    throw new RuntimeException("stub");
  }

  public abstract boolean onCreate();

  public abstract Cursor query(
      Uri uri, String[] projection, String selection, String[] selectionArgs, String sortOrder);

  public native String[] getStreamTypes(Uri uri, String mimeTypeFilter);

  public abstract String getType(Uri uri);

  public abstract Uri insert(Uri uri, ContentValues values);

  public abstract int delete(Uri uri, String selection, String[] selectionArgs);

  public abstract int update(Uri uri, ContentValues values, String selection, String[] selectionArgs);

  public android.os.ParcelFileDescriptor openFile(Uri uri, String mode) throws java.io.FileNotFoundException {
    throw new RuntimeException("stub");
  }

  public Bundle call(String method, String arg, Bundle extras) {
    throw new RuntimeException("stub");
  }
}
