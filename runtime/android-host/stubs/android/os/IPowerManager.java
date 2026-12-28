package android.os;

public interface IPowerManager {
  abstract class Stub extends Binder implements IPowerManager {
    public Stub() {}
  }

  void acquireWakeLock(IBinder lock, int flags, String tag, String packageName, WorkSource ws, String historyTag,
      int displayId, IWakeLockCallback callback);

  void releaseWakeLock(IBinder lock, int flags);

  void updateWakeLockWorkSource(IBinder lock, WorkSource ws, String historyTag);

  boolean isWakeLockLevelSupported(int level);

  boolean isInteractive();

  PowerSaveState getPowerSaveState(int serviceType);
}
