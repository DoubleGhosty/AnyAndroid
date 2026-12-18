package aa.host.services;

import android.app.appfunctions.IAppFunctionManager;
import android.app.appfunctions.IIsAppFunctionEnabledCallback;
import android.app.appfunctions.ISetAppFunctionEnabledCallback;
import android.os.Binder;
import android.os.ParcelableException;

/**
 * The "app_function" service (AppFunctionManagerServiceImpl of Android 17) for a device where no
 * application has indexed app functions: the runtime metadata the service looks up in AppSearch
 * (database "apps-db") never holds the function asked for. As AOSP does, the calling package is
 * checked against the caller's uid (a SecurityException otherwise), then the request runs on a
 * background thread and fails with the callback's onError, the exception wrapped in a
 * ParcelableException. GmsCore enables its app functions at start (AppFunctionsInitIntentOperation)
 * and logs the failure; without the service it crashed (getSystemService(AppFunctionManager) null).
 *
 * Not done: functions registered by applications (registerAppFunctions), observers, execution.
 */
public final class AppFunctionService extends IAppFunctionManager.Stub {
  private final PackageService packages;

  public AppFunctionService(PackageService packages) {
    this.packages = packages;
  }

  /** CallerValidatorImpl.validateCallingPackage: the package must belong to the calling uid. */
  private String validateCallingPackage(String callingPackage) {
    int uid = Binder.getCallingUid();
    String[] own = packages.getPackagesForUid(uid);
    if (own != null) {
      for (String p : own) if (p.equals(callingPackage)) return callingPackage;
    }
    throw new SecurityException("Specified calling package [" + callingPackage + "] does not match the calling uid " + uid);
  }

  private static IllegalArgumentException notFound(String functionIdentifier) {
    return new IllegalArgumentException("App function not found: " + functionIdentifier);
  }

  public void setAppFunctionEnabled(String callingPackage, String functionIdentifier, android.os.UserHandle userHandle,
      int enabledState, ISetAppFunctionEnabledCallback callback) {
    String validated;
    try {
      validated = validateCallingPackage(callingPackage);
    } catch (SecurityException e) {
      deliver(() -> callback.onError(new ParcelableException(e)));
      return;
    }
    deliver(() -> callback.onError(new ParcelableException(notFound(functionIdentifier))));
  }

  public void isAppFunctionEnabled(String functionIdentifier, String targetPackage, String callingPackage,
      android.os.UserHandle userHandle, IIsAppFunctionEnabledCallback callback) {
    try {
      validateCallingPackage(callingPackage);
    } catch (SecurityException e) {
      deliver(() -> callback.onError(new ParcelableException(e)));
      return;
    }
    deliver(() -> callback.onError(new ParcelableException(notFound(functionIdentifier))));
  }

  interface Call {
    void run() throws android.os.RemoteException;
  }

  /** THREAD_POOL_EXECUTOR: the callback is called on a thread of the service, not the caller's. */
  private static void deliver(Call call) {
    Thread t = new Thread(() -> {
      try {
        call.run();
      } catch (android.os.RemoteException e) {
        // the caller died
      }
    }, "AppFunctionService");
    t.setDaemon(true);
    t.start();
  }
}
