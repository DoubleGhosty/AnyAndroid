package android.media.session;

public interface IActiveSessionsListener extends android.os.IInterface {
  void onActiveSessionsChanged(java.util.List<MediaSession.Token> sessions);
}
