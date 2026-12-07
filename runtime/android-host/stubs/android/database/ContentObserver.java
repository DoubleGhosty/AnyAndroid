package android.database;

import android.net.Uri;
import android.os.Handler;

public abstract class ContentObserver {
  public ContentObserver(Handler handler) {}

  public final IContentObserver getContentObserver() {
    throw new RuntimeException("stub");
  }

  public void onChange(boolean selfChange, Uri uri) {}
}
