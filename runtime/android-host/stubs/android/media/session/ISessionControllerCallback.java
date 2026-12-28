package android.media.session;

import android.content.pm.ParceledListSlice;
import android.media.MediaMetadata;
import android.os.Bundle;
import android.os.IInterface;

public interface ISessionControllerCallback extends IInterface {
  void onEvent(String event, Bundle extras);
  void onExtrasChanged(Bundle extras);
  void onMetadataChanged(MediaMetadata metadata);
  void onPlaybackStateChanged(PlaybackState state);
  void onQueueChanged(ParceledListSlice queue);
  void onQueueTitleChanged(CharSequence title);
  void onSessionDestroyed();
  void onVolumeInfoChanged(MediaController.PlaybackInfo info);
}
