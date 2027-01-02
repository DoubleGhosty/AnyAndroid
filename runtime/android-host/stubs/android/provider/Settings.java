package android.provider;

public final class Settings {
  public static final class System {
    public static int getInt(android.content.ContentResolver cr, String name, int def) {
      throw new RuntimeException("stub");
    }

    public static boolean putInt(android.content.ContentResolver cr, String name, int value) {
      throw new RuntimeException("stub");
    }
  }

  public static final class Global {
    public static String getString(android.content.ContentResolver resolver, String name) {
      throw new RuntimeException("stub");
    }

    public static int getInt(android.content.ContentResolver cr, String name, int def) {
      throw new RuntimeException("stub");
    }

    public static boolean putInt(android.content.ContentResolver cr, String name, int value) {
      throw new RuntimeException("stub");
    }
  }

  public static final class Secure {
    public static String getString(android.content.ContentResolver resolver, String name) {
      throw new RuntimeException("stub");
    }

    public static boolean putString(android.content.ContentResolver resolver, String name, String value) {
      throw new RuntimeException("stub");
    }

    public static int getInt(android.content.ContentResolver cr, String name, int def) {
      throw new RuntimeException("stub");
    }

    public static boolean putInt(android.content.ContentResolver cr, String name, int value) {
      throw new RuntimeException("stub");
    }
  }
}
