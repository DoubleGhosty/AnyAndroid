package android.content;

// Declaration of the framework interface for javac only (see ../../../README.md).
public interface ServiceConnection {
  void onServiceConnected(ComponentName name, android.os.IBinder service);

  void onServiceDisconnected(ComponentName name);
}
