package aa.host.services;

import android.os.Binder;
import android.os.Handler;
import android.view.inputmethod.ImeTracker;
import com.android.internal.infra.AndroidFuture;
import com.android.internal.inputmethod.IImeTracker;
import java.util.ArrayList;
import java.util.HashMap;
import java.util.LinkedHashMap;
import java.util.List;
import java.util.Map;
import java.util.concurrent.TimeoutException;

/**
 * ImeTrackerService of Android 17: the requests to show or hide the keyboard, from their start to their end, or to their
 * timeout. What it keeps of each is for dumpsys and the metrics there; here, for who waits until none is pending.
 */
final class ImeTrackerService extends IImeTracker.Stub {
  private static final long TIMEOUT_MS = 10000;
  private static final int COMPLETED_CAPACITY = 200, ACTIVE_CAPACITY = 1000;

  /** History.Entry. */
  private static final class Entry {
    String tag;
    boolean started;
    boolean finished;
  }

  private final PackageService packages;
  private final Handler handler;
  private final Map<Long, Entry> active = new HashMap<>();
  private final Map<Long, Entry> completed = new LinkedHashMap<Long, Entry>() {
    @Override
    protected boolean removeEldestEntry(Map.Entry<Long, Entry> eldest) {
      return size() > COMPLETED_CAPACITY;
    }
  };
  private final List<AndroidFuture> waiting = new ArrayList<>();

  ImeTrackerService(PackageService packages, Handler handler) {
    super(LocalPermissionEnforcer.INSTANCE);
    this.packages = packages;
    this.handler = handler;
  }

  /** The entry of the token, new if it is to be followed; null if it is another request's, over, or one too many. */
  private Entry entry(ImeTracker.Token token, boolean start) {
    long id = token.getId();
    Entry e = active.get(id);
    if (e != null) return token.getTag().equals(e.tag) ? e : null;
    if ((!start && completed.containsKey(id)) || active.size() >= ACTIVE_CAPACITY) return null;
    Entry added = new Entry();
    added.tag = token.getTag();
    active.put(id, added);
    handler.postDelayed(() -> {
      synchronized (this) {
        if (active.get(id) == added) complete(id, added);
      }
    }, TIMEOUT_MS);
    return added;
  }

  private void complete(long id, Entry e) {
    active.remove(id);
    completed.put(id, e);
    if (!active.isEmpty()) return;
    for (AndroidFuture w : waiting) w.complete(null);
    waiting.clear();
  }

  @Override
  public synchronized void onStart(ImeTracker.Token statsToken, int uid, int type, int origin, int reason, boolean fromUser,
      int userId, int displayId, long startWallTimeMs, long startTimestampMs) {
    Entry e = entry(statsToken, true);
    if (e == null || e.started) return;
    e.started = true;
    if (e.finished) complete(statsToken.getId(), e);
  }

  @Override
  public synchronized void onProgress(ImeTracker.Token statsToken, int phase) {
    entry(statsToken, false);
  }

  private synchronized void onFinished(ImeTracker.Token token) {
    Entry e = entry(token, false);
    if (e == null || e.finished) return;
    e.finished = true;
    if (e.started) complete(token.getId(), e);
  }

  @Override
  public void onFailed(ImeTracker.Token statsToken, int phase) {
    onFinished(statsToken);
  }

  @Override
  public void onCancelled(ImeTracker.Token statsToken, int phase) {
    onFinished(statsToken);
  }

  @Override
  public void onShown(ImeTracker.Token statsToken) {
    onFinished(statsToken);
  }

  @Override
  public void onHidden(ImeTracker.Token statsToken) {
    onFinished(statsToken);
  }

  @Override
  public void onDispatched(ImeTracker.Token statsToken) {
    onFinished(statsToken);
  }

  private void enforceTest() {
    int uid = Binder.getCallingUid();
    if (uid != 0 && uid != 1000 && packages.checkUidPermission("android.permission.TEST_INPUT_METHOD", uid) != 0) {
      throw new SecurityException("Access denied, requires: android.permission.TEST_INPUT_METHOD");
    }
  }

  @Override
  public void waitUntilNoPendingRequests(AndroidFuture future, long timeoutMs) {
    enforceTest();
    synchronized (this) {
      if (active.isEmpty()) {
        future.complete(null);
        return;
      }
      waiting.add(future);
      handler.postDelayed(() -> {
        synchronized (this) {
          if (waiting.remove(future)) future.completeExceptionally(new TimeoutException());
        }
      }, timeoutMs);
    }
  }

  @Override
  public void finishTrackingPendingRequests(AndroidFuture future) {
    enforceTest();
    synchronized (this) {
      active.clear();
    }
    future.complete(null);
  }
}
