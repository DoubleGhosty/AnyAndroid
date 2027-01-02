package android.content;

public final class ComponentName {
  public ComponentName(String pkg, String cls) {}

  public ComponentName(Context pkg, Class<?> cls) {}

  public static ComponentName unflattenFromString(String str) {
    throw new RuntimeException("stub");
  }

  public String getPackageName() {
    return null;
  }

  public String getClassName() {
    return null;
  }

  public String flattenToShortString() {
    throw new RuntimeException("stub");
  }
}
