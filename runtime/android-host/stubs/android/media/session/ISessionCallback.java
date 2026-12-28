package android.media.session;

import android.content.Intent;
import android.media.Rating;
import android.net.Uri;
import android.os.Bundle;
import android.os.IInterface;
import android.os.ResultReceiver;

public interface ISessionCallback extends IInterface {
  void onAdjustVolume(String caller, int pid, int uid, int direction);
  void onCommand(String caller, int pid, int uid, String command, Bundle args, ResultReceiver cb);
  void onCustomAction(String caller, int pid, int uid, String action, Bundle args);
  void onFastForward(String caller, int pid, int uid);
  void onMediaButton(String caller, int pid, int uid, Intent mediaButtonIntent, int sequenceNumber, ResultReceiver cb);
  void onMediaButtonFromController(String caller, int pid, int uid, Intent mediaButtonIntent);
  void onNext(String caller, int pid, int uid);
  void onPause(String caller, int pid, int uid);
  void onPlay(String caller, int pid, int uid);
  void onPlayFromMediaId(String caller, int pid, int uid, String mediaId, Bundle extras);
  void onPlayFromSearch(String caller, int pid, int uid, String query, Bundle extras);
  void onPlayFromUri(String caller, int pid, int uid, Uri uri, Bundle extras);
  void onPrepare(String caller, int pid, int uid);
  void onPrepareFromMediaId(String caller, int pid, int uid, String mediaId, Bundle extras);
  void onPrepareFromSearch(String caller, int pid, int uid, String query, Bundle extras);
  void onPrepareFromUri(String caller, int pid, int uid, Uri uri, Bundle extras);
  void onPrevious(String caller, int pid, int uid);
  void onRate(String caller, int pid, int uid, Rating rating);
  void onRewind(String caller, int pid, int uid);
  void onSeekTo(String caller, int pid, int uid, long pos);
  void onSetPlaybackSpeed(String caller, int pid, int uid, float speed);
  void onSetVolumeTo(String caller, int pid, int uid, int value);
  void onSkipToTrack(String caller, int pid, int uid, long id);
  void onStop(String caller, int pid, int uid);
}
