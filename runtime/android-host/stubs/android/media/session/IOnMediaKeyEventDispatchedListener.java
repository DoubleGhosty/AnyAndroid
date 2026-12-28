package android.media.session;

import android.os.IInterface;
import android.view.KeyEvent;

public interface IOnMediaKeyEventDispatchedListener extends IInterface {
  void onMediaKeyEventDispatched(KeyEvent event, String packageName, MediaSession.Token sessionToken);
}
