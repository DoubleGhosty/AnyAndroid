package android.content;

import android.net.Uri;
import java.util.Set;

public class IntentFilter {
  public final int getPriority() {
    throw new RuntimeException("stub");
  }

  public final boolean hasCategory(String category) {
    throw new RuntimeException("stub");
  }

  public final boolean handleAllWebDataURI() {
    throw new RuntimeException("stub");
  }

  public final int countActions() {
    throw new RuntimeException("stub");
  }

  public final String getAction(int index) {
    throw new RuntimeException("stub");
  }

  public final int match(ContentResolver resolver, Intent intent, boolean resolve, String logTag) {
    throw new RuntimeException("stub");
  }

  public final int match(String action, String type, String scheme, Uri data, Set<String> categories, String logTag,
      boolean supportWildcards, java.util.Collection<String> ignoreActions) {
    throw new RuntimeException("stub");
  }

  public final int match(String action, String type, String scheme, Uri data, Set<String> categories, String logTag) {
    return 0;
  }
}
