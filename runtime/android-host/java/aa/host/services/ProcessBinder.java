package aa.host.services;

import aa.host.Reflect;
import android.os.Binder;
import android.os.Handler;
import android.os.IBinder;
import android.os.Looper;
import android.os.Parcel;
import android.os.RemoteException;
import java.util.Map;
import java.util.concurrent.ConcurrentHashMap;
import java.util.concurrent.ExecutorService;
import java.util.concurrent.Executors;
import java.util.concurrent.atomic.AtomicInteger;

/**
 * The binder of a service declared in another process (android:process), which AnyAndroid runs
 * in the application's process. On a phone, a call to it is a Binder transaction: it runs on a
 * binder thread of the service's process while the caller waits, and that process has a main
 * thread of its own. Here the call runs on a thread of that process's binder pool; a caller on
 * the main thread keeps running its Looper's messages while it waits, standing for the other
 * process's main thread (a service that waits for its main Looper, as Volley delivers there,
 * would otherwise wait for its own caller). Not on a phone: that re-entrancy of the caller's
 * main thread, for the time of the call. A oneway call runs on a copy of its arguments and is
 * not waited for.
 */
final class ProcessBinder extends Binder {
  /** IBinder.FLAG_ONEWAY. */
  private static final int FLAG_ONEWAY = 1;
  private static final Map<String, ExecutorService> pools = new ConcurrentHashMap<>();

  private final IBinder target;
  private final ExecutorService pool;

  ProcessBinder(IBinder target, String processName) {
    this.target = target;
    this.pool = pools.computeIfAbsent(processName, name -> {
      AtomicInteger n = new AtomicInteger(1);
      return Executors.newCachedThreadPool(r -> {
        Thread t = new Thread(r, "binder:" + name + "_" + n.getAndIncrement());
        t.setDaemon(true);
        return t;
      });
    });
  }

  @Override
  public String getInterfaceDescriptor() {
    try {
      return (String) Reflect.call(target, "getInterfaceDescriptor");
    } catch (RuntimeException e) {
      return null;
    }
  }

  @Override
  protected boolean onTransact(int code, Parcel data, Parcel reply, int flags) throws RemoteException {
    // The caller's identity goes with the transaction: a call of system_server to an account
    // authenticator stays one on the binder thread (AccountService.isCallingAuthenticator).
    boolean fromAccounts = AccountService.isCallingAuthenticator();
    if ((flags & FLAG_ONEWAY) != 0) {
      Parcel copy = Parcel.obtain();
      copy.appendFrom(data, 0, data.dataSize());
      pool.execute(() -> AccountService.asAuthenticatorCaller(fromAccounts, () -> {
        try {
          Reflect.call(target, "transact", code, copy, null, flags);
        } finally {
          copy.recycle();
        }
      }));
      return true;
    }
    Looper main = Looper.getMainLooper();
    boolean onMain = Looper.myLooper() == main;
    java.util.concurrent.CompletableFuture<Object> call = new java.util.concurrent.CompletableFuture<>();
    pool.execute(() -> {
      try {
        AccountService.asAuthenticatorCaller(fromAccounts,
            () -> call.complete(Reflect.call(target, "transact", code, data, reply, flags)));
      } catch (Throwable t) {
        call.completeExceptionally(t);
      }
      // After the result: the waiting main thread finds the call done when it wakes.
      if (onMain) new Handler(main).post(() -> {});
    });
    try {
      if (onMain) {
        // As Looper.loop: the calling identity cleared, the slow-dispatch threshold of the
        // log.looper.* properties (-1: the Looper's own).
        long ident = Binder.clearCallingIdentity();
        Object threshold = Reflect.callStatic(Looper.class, "getThresholdOverride");
        try {
          while (!call.isDone()) {
            Reflect.callStatic(Looper.class, "loopOnce", main, ident, threshold);
          }
        } finally {
          Binder.restoreCallingIdentity(ident);
        }
      }
      return (Boolean) call.get();
    } catch (java.util.concurrent.ExecutionException e) {
      Throwable cause = e.getCause();
      if (cause instanceof RuntimeException) throw (RuntimeException) cause;
      if (cause instanceof Error) throw (Error) cause;
      throw new IllegalStateException(cause);
    } catch (InterruptedException e) {
      Thread.currentThread().interrupt();
      throw new IllegalStateException(e);
    }
  }
}
