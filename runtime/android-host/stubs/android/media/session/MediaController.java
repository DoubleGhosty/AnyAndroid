package android.media.session;

import android.media.AudioAttributes;
import android.media.MediaMetadata;
import android.os.Bundle;

public final class MediaController {
  public static final class PlaybackInfo {
    public PlaybackInfo(int type, int control, int max, int current, AudioAttributes attrs, String volumeControlId) {}
  }

  public abstract static class Callback {
    public Callback() {}

    public void onMetadataChanged(MediaMetadata metadata) {}

    public void onPlaybackStateChanged(PlaybackState state) {}

    public void onQueueChanged(java.util.List<MediaSession.QueueItem> queue) {}

    public void onSessionDestroyed() {}

    public void onSessionEvent(String event, Bundle extras) {}
  }
}
