package android.media.session;

import android.os.Bundle;

public final class MediaSession {
  public static final class Token {
    public Token(int uid, ISessionController binder) {}
  }

  public static final class QueueItem {}

  public abstract static class Callback {
    public Callback() {}

    public void onCustomAction(String action, Bundle extras) {}

    public void onPause() {}

    public void onPlay() {}

    public void onSeekTo(long pos) {}

    public void onSkipToQueueItem(long id) {}
  }
}
