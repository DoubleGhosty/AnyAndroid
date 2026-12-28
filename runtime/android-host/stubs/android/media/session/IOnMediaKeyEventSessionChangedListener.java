package android.media.session;

import android.os.IInterface;

public interface IOnMediaKeyEventSessionChangedListener extends IInterface {
  void onMediaKeyEventSessionChanged(String packageName, MediaSession.Token sessionToken);
}
