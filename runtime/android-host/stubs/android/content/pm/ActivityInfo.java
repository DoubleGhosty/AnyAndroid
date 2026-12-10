package android.content.pm;

public class ActivityInfo extends ComponentInfo {
  public String permission;
  public int launchMode;
  public int flags;
  public int screenOrientation;
  public String taskAffinity;

  public int getRealConfigChanged() {
    return 0;
  }

  public int getThemeResource() {
    return 0;
  }
}
