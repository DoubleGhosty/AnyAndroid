package android.view;

public interface IWindowId extends android.os.IInterface {
  abstract class Stub extends android.os.Binder implements IWindowId {
    public Stub() {}

    @Override
    public android.os.IBinder asBinder() {
      return this;
    }
  }

  boolean isFocused();

  void registerFocusObserver(IWindowFocusObserver observer);

  void unregisterFocusObserver(IWindowFocusObserver observer);
}
