package android.content.pm;

import android.os.Binder;

public interface IShortcutService {
  abstract class Stub extends Binder implements IShortcutService {
    public Stub() {}

    public static IShortcutService asInterface(android.os.IBinder obj) {
      throw new RuntimeException("stub");
    }
  }
}
