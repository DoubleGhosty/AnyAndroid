package android.os;

public interface IUserManager {
  abstract class Stub extends Binder implements IUserManager {
    public Stub() {}

    public static IUserManager asInterface(IBinder obj) {
      throw new RuntimeException("stub");
    }
  }

  boolean isUserRunning(int userId);

  boolean isUserUnlocked(int userId);

  boolean isUserUnlockingOrUnlocked(int userId);

  boolean hasUserRestriction(String restrictionKey, int userId);

  boolean isDemoUser(int userId);

  boolean isRestricted(int userId);

  boolean isQuietModeEnabled(int userId);
}
