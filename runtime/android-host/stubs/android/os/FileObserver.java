package android.os;

public abstract class FileObserver {
  public FileObserver(java.io.File file, int mask) {}

  public abstract void onEvent(int event, String path);

  public void startWatching() {}

  public void stopWatching() {}
}
