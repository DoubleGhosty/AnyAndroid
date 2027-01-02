package android.view;

import android.os.Binder;
import android.os.IInterface;

public interface IWindow extends IInterface {
  abstract class Stub extends Binder implements IWindow {
    public Stub() {}
  }

  void dispatchDragEvent(DragEvent event) throws android.os.RemoteException;

  void insetsControlChanged(InsetsState insetsState, InsetsSourceControl.Array activeControls);
}
