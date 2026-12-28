package com.android.internal.inputmethod;

import android.os.Binder;
import android.view.inputmethod.ImeTracker;
import com.android.internal.infra.AndroidFuture;

public interface IImeTracker {
  abstract class Stub extends Binder implements IImeTracker {
    public Stub(android.os.PermissionEnforcer enforcer) {}
  }

  void onStart(ImeTracker.Token statsToken, int uid, int type, int origin, int reason, boolean fromUser, int userId,
      int displayId, long startWallTimeMs, long startTimestampMs);
  void onProgress(ImeTracker.Token statsToken, int phase);
  void onFailed(ImeTracker.Token statsToken, int phase);
  void onCancelled(ImeTracker.Token statsToken, int phase);
  void onShown(ImeTracker.Token statsToken);
  void onHidden(ImeTracker.Token statsToken);
  void onDispatched(ImeTracker.Token statsToken);
  void waitUntilNoPendingRequests(AndroidFuture future, long timeoutMs);
  void finishTrackingPendingRequests(AndroidFuture future);
}
