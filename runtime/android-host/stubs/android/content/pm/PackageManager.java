package android.content.pm;

public abstract class PackageManager {
  public static final class Property {}

  public static class NameNotFoundException extends Exception {}

  public ApplicationInfo getApplicationInfo(String packageName, int flags) throws NameNotFoundException {
    throw new RuntimeException("stub");
  }

  public CharSequence getApplicationLabel(ApplicationInfo info) {
    throw new RuntimeException("stub");
  }
}
