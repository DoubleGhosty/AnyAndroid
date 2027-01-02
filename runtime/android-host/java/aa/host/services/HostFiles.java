package aa.host.services;

import android.app.ActivityThread;
import android.app.ContentProviderHolder;
import android.content.ClipData;
import android.content.ClipDescription;
import android.content.ContentProvider;
import android.content.ContentValues;
import android.content.pm.ApplicationInfo;
import android.content.pm.ProviderInfo;
import android.database.Cursor;
import android.database.MatrixCursor;
import android.net.Uri;
import android.os.ParcelFileDescriptor;
import android.webkit.MimeTypeMap;
import java.io.FileNotFoundException;
import java.util.LinkedHashSet;
import java.util.Map;
import java.util.Set;
import java.util.concurrent.ConcurrentHashMap;

/**
 * The files and the pictures that the user copies on the PC (bridge.h, HostClip), as content URIs that an application
 * may read while it was given them. The provider is that of the shell, by which a PC reaches a device (`adb`): a
 * URI permission never comes from the system itself. It is not exported, and where a file is on the PC stays unknown.
 */
final class HostFiles extends ContentProvider {
  static final String AUTHORITY = "com.android.shell.host";
  static final int UID = 2000;  // Process.SHELL_UID

  private static final ProviderInfo INFO = new ProviderInfo();

  static {
    INFO.authority = AUTHORITY;
    INFO.packageName = "com.android.shell";
    INFO.name = HostFiles.class.getName();
    INFO.grantUriPermissions = true;
    INFO.applicationInfo = new ApplicationInfo();
    INFO.applicationInfo.packageName = INFO.packageName;
    INFO.applicationInfo.uid = UID;
  }

  private static ContentProviderHolder holder;
  /** What the clip has, by the last part of its URI. */
  private static final Map<String, Entry> entries = new ConcurrentHashMap<>();

  private static final class Entry {
    final int id;  // nativeOpen's
    final String name, type;
    final long size;

    Entry(int id, String name, long size, String type) {
      this.id = id;
      this.name = name;
      this.size = size;
      this.type = type;
    }
  }

  /** A descriptor of the file, for reading; -1 when it is no longer in the clip, or cannot be read. */
  private static native int nativeOpen(int id);

  static ProviderInfo info() {
    return INFO;
  }

  /** In system_server, as the "settings" provider. */
  static synchronized ContentProviderHolder holder() {
    if (holder == null) {
      HostFiles provider = new HostFiles();
      provider.attachInfo(ActivityThread.currentSystemContext(), INFO);
      aa.host.Reflect.set(provider, "mMyUid", UID);
      holder = new ContentProviderHolder(INFO);
      holder.provider = provider.getIContentProvider();
      holder.noReleaseNeeded = true;
    }
    return holder;
  }

  /** The clip of the files that `host` has from `from` on: number, name, size, and MIME type or "" (host_clipboard.cpp). */
  static ClipData clip(String label, String[] host, int from) {
    entries.clear();
    Set<String> types = new LinkedHashSet<>();
    ClipData.Item[] items = new ClipData.Item[(host.length - from) / 4];
    for (int i = 0; i < items.length; i++) {
      int at = from + 4 * i;
      String type = host[at + 3].isEmpty() ? typeOf(host[at + 1]) : host[at + 3];
      String key = java.util.UUID.randomUUID().toString();
      entries.put(key, new Entry(Integer.parseInt(host[at]), host[at + 1], Long.parseLong(host[at + 2]), type));
      types.add(type);
      items[i] = new ClipData.Item(Uri.parse("content://" + AUTHORITY + "/" + key));
    }
    ClipData clip = new ClipData(label, types.toArray(new String[0]), items[0]);
    for (int i = 1; i < items.length; i++) clip.addItem(items[i]);
    return clip;
  }

  private static String typeOf(String name) {
    String extension = name.substring(name.lastIndexOf('.') + 1).toLowerCase(java.util.Locale.ROOT);
    String type = MimeTypeMap.getSingleton().getMimeTypeFromExtension(extension);
    return type == null ? "application/octet-stream" : type;
  }

  private static Entry entry(Uri uri) {
    return entries.get(String.valueOf(uri.getLastPathSegment()));
  }

  @Override
  public boolean onCreate() {
    return true;
  }

  @Override
  public String getType(Uri uri) {
    Entry e = entry(uri);
    return e == null ? null : e.type;
  }

  /** As DocumentsProvider: a field of text takes the text of a file that says it is one (ClipData.Item.coerceToText). */
  @Override
  public String[] getStreamTypes(Uri uri, String mimeTypeFilter) {
    Entry e = entry(uri);
    return e != null && ClipDescription.compareMimeTypes(e.type, mimeTypeFilter) ? new String[] {e.type} : null;
  }

  /** OpenableColumns, as a FileProvider answers. */
  @Override
  public Cursor query(Uri uri, String[] projection, String selection, String[] selectionArgs, String sortOrder) {
    Entry e = entry(uri);
    String[] columns = projection == null ? new String[] {"_display_name", "_size"} : projection;
    MatrixCursor cursor = new MatrixCursor(columns, 1);
    if (e == null) return cursor;
    Object[] row = new Object[columns.length];
    for (int i = 0; i < row.length; i++) {
      if ("_display_name".equals(columns[i])) row[i] = e.name;
      else if ("_size".equals(columns[i])) row[i] = e.size;
      else if ("mime_type".equals(columns[i])) row[i] = e.type;
    }
    cursor.addRow(row);
    return cursor;
  }

  @Override
  public ParcelFileDescriptor openFile(Uri uri, String mode) throws FileNotFoundException {
    if (!"r".equals(mode)) throw new FileNotFoundException("Read-only: " + uri);
    Entry e = entry(uri);
    int fd = e == null ? -1 : nativeOpen(e.id);
    if (fd < 0) throw new FileNotFoundException("No such file: " + uri);
    return ParcelFileDescriptor.adoptFd(fd);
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
