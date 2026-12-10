package android.content.pm;

public class ActivityInfo extends ComponentInfo {
  public String permission;
  public int launchMode;
  public int flags;

  public int getThemeResource() {
    return 0;
  }
}
