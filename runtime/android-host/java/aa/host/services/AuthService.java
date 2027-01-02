package aa.host.services;

import aa.host.HostHello;
import aa.host.Reflect;
import android.app.ActivityThread;
import android.content.pm.ApplicationInfo;
import android.content.res.Resources;
import android.hardware.biometrics.IAuthService;
import android.hardware.biometrics.IBiometricServiceReceiver;
import android.hardware.biometrics.PromptInfo;
import android.os.Binder;
import android.os.Handler;
import android.os.HandlerThread;
import android.os.IBinder;
import android.os.RemoteException;
import android.util.Log;
import java.util.ArrayList;
import java.util.List;

/**
 * The "auth" service (AuthService, BiometricService and AuthSession of Android 17, and what AuthController of SystemUI decides)
 * of a device without a biometric sensor, whose screen lock credential is Windows Hello ({@link DeviceCredential}): the prompt
 * of BiometricPrompt is that of Windows, with the texts of the application. Windows takes a face or a finger as well as the
 * PIN, and does not tell which: it is never said to be a biometric.
 *
 * <p>Windows tells how a request ended, not each wrong attempt, and has no other button than its own: onAuthenticationFailed
 * (which Android never sends for a credential either) and onDialogDismissed are not sent.
 *
 * <p>Not done: the logo and the content view of the application (Windows shows text only), Identity Check, enrolment.
 */
public final class AuthService extends IAuthService.Stub {
  private static final String TAG = "AuthService";
  private static final String INTERNAL = "android.permission.USE_BIOMETRIC_INTERNAL", TEST = "android.permission.TEST_BIOMETRIC",
      ADVANCED = "android.permission.SET_BIOMETRIC_DIALOG_ADVANCED";

  /** BiometricManager.Authenticators. */
  private static final int DEVICE_CREDENTIAL = 0x8000, BIOMETRIC_MASK = 0x7fff, BIOMETRIC_STRONG = 0xf, BIOMETRIC_WEAK = 0xff,
      IDENTITY_CHECK = 0x10000, DEVICE_CREDENTIAL_AND_IDENTITY_CHECK = 0x20000;
  /** BiometricConstants.BIOMETRIC_ERROR_*. */
  private static final int HW_UNAVAILABLE = 1, CANCELED = 5, LOCKOUT = 7, USER_CANCELED = 10, HW_NOT_PRESENT = 12,
      NO_DEVICE_CREDENTIAL = 14, IDENTITY_CHECK_NOT_ACTIVE = 20;
  /** BiometricManager.BIOMETRIC_ERROR_NONE_ENROLLED, which NO_DEVICE_CREDENTIAL is for canAuthenticate. */
  private static final int SUCCESS = 0, NONE_ENROLLED = 11;
  /** BiometricAuthenticator.TYPE_*. */
  private static final int TYPE_NONE = 0, TYPE_CREDENTIAL = 1;
  /** BiometricPrompt.AUTHENTICATION_RESULT_TYPE_DEVICE_CREDENTIAL. */
  private static final int RESULT_DEVICE_CREDENTIAL = 1;
  private static final int OP_USE_BIOMETRIC = 78;

  private final PackageService packages;
  private final AppOpsService appOps;
  private final Handler handler;
  private long lastRequest;
  /** On the handler's thread only. */
  private Session current;
  /** The thread of the last question: Windows takes one at a time. */
  private Thread asker;

  public AuthService(PackageService packages, AppOpsService appOps) {
    super(LocalPermissionEnforcer.INSTANCE);
    this.packages = packages;
    this.appOps = appOps;
    HandlerThread thread = new HandlerThread("BiometricServiceHandler");
    thread.setDaemon(true);
    thread.start();
    handler = new Handler(thread.getLooper());
    ForegroundUids.listenImportance(() -> handler.post(this::endIfBehind));
  }

  // --- Permissions ---------------------------------------------------------------------------------------------

  private boolean holds(String permission, int uid) {
    return uid == 0 || uid % 100000 == 1000 || packages.checkUidPermission(permission, uid) == 0;
  }

  private void enforce(String permission) {
    enforce(permission, "Must have " + permission.substring(permission.lastIndexOf('.') + 1) + " permission");
  }

  private void enforce(String permission, String message) {
    int uid = Binder.getCallingUid();
    if (!holds(permission, uid)) {
      throw new SecurityException(message + ": Neither user " + uid + " nor current process has " + permission + ".");
    }
  }

  /** checkPermission, or checkInternalPermission about another user. */
  private void checkPermission(int userId) {
    if (userId != Binder.getCallingUid() / 100000) {
      enforce(INTERNAL);
    } else if (!holds("android.permission.USE_FINGERPRINT", Binder.getCallingUid())) {
      enforce("android.permission.USE_BIOMETRIC");
    }
  }

  // --- What the device has (PreAuthInfo, Utils) ------------------------------------------------------------------

  /** Utils.isValidAuthenticatorConfig; the permission it asks for is the system's there. */
  private static void checkConfiguration(int authenticators) {
    int biometric = authenticators & BIOMETRIC_MASK;
    boolean known = (authenticators & ~(DEVICE_CREDENTIAL | BIOMETRIC_MASK | IDENTITY_CHECK | DEVICE_CREDENTIAL_AND_IDENTITY_CHECK)) == 0;
    boolean valid = authenticators == 0 || known && (biometric == 0 && (authenticators & DEVICE_CREDENTIAL) != 0
        || biometric == BIOMETRIC_STRONG || biometric == BIOMETRIC_WEAK || (authenticators & IDENTITY_CHECK) != 0
        || authenticators == DEVICE_CREDENTIAL_AND_IDENTITY_CHECK);
    if (!valid) throw new SecurityException("Invalid authenticator configuration");
  }

  /** PreAuthInfo.getPreAuthenticateStatus without a sensor: an error of BiometricConstants, or SUCCESS. */
  private static int status(int authenticators) {
    if ((authenticators & DEVICE_CREDENTIAL) != 0) return DeviceCredential.isSet() ? SUCCESS : NO_DEVICE_CREDENTIAL;
    boolean identityOnly = (authenticators & BIOMETRIC_MASK) == 0
        && (authenticators & (IDENTITY_CHECK | DEVICE_CREDENTIAL_AND_IDENTITY_CHECK)) != 0;
    return identityOnly ? IDENTITY_CHECK_NOT_ACTIVE : HW_NOT_PRESENT;
  }

  private static int modality(int authenticators) {
    return (authenticators & DEVICE_CREDENTIAL) != 0 ? TYPE_CREDENTIAL : TYPE_NONE;
  }

  @Override
  public int canAuthenticate(String opPackageName, int userId, int authenticators, int displayId) {
    checkPermission(userId);
    checkConfiguration(authenticators);
    int status = status(authenticators);
    return status == NO_DEVICE_CREDENTIAL ? NONE_ENROLLED : status;
  }

  @Override
  public boolean hasEnrolledBiometrics(int userId, String opPackageName) {
    enforce(INTERNAL);
    return false;
  }

  @Override
  public List<?> getSensorProperties(String opPackageName) {
    if (!holds(TEST, Binder.getCallingUid())) enforce(INTERNAL);
    return new ArrayList<>();
  }

  /**
   * getAuthenticatorIds: the ids of the strong sensors with an enrolment (BiometricService): no
   * sensor, none. Keystore asks from the applications, so their own user needs no permission.
   */
  @Override
  public long[] getAuthenticatorIds(int userId) {
    if (userId != Binder.getCallingUid() / 100000) enforce(INTERNAL, "Must have " + INTERNAL + " permission.");
    return new long[0];
  }

  @Override
  public long getLastAuthenticationTime(int userId, int authenticators) {
    checkPermission(userId);
    long id = DeviceCredential.secureUserId();
    if (id == 0) return -1;  // BIOMETRIC_NO_AUTHENTICATION
    if ((authenticators & (DEVICE_CREDENTIAL | BIOMETRIC_STRONG)) == 0) {
      throw new IllegalArgumentException("authenticators must not be empty");
    }
    return (authenticators & DEVICE_CREDENTIAL) != 0 ? DeviceCredential.lastVerified(id) : -1;
  }

  @Override
  public CharSequence getButtonLabel(int userId, String opPackageName, int authenticators, int displayId) {
    return text(userId, authenticators, "screen_lock_app_setting_name");
  }

  @Override
  public CharSequence getPromptMessage(int userId, String opPackageName, int authenticators, int displayId) {
    return text(userId, authenticators, "screen_lock_dialog_default_subtitle");
  }

  @Override
  public CharSequence getSettingName(int userId, String opPackageName, int authenticators) {
    return text(userId, authenticators, "screen_lock_app_setting_name");
  }

  /** Null when no credential is asked for. */
  private CharSequence text(int userId, int authenticators, String name) {
    checkPermission(userId);
    checkConfiguration(authenticators);
    return modality(authenticators) == TYPE_CREDENTIAL ? string(name) : null;
  }

  private static String string(String name) {
    Resources system = Resources.getSystem();
    return system.getString(system.getIdentifier(name, "string", "android"));
  }

  // --- Requests ------------------------------------------------------------------------------------------------

  /** A request of an application that is being shown. All but {@link #run} is on the handler's thread. */
  private final class Session implements Runnable, IBinder.DeathRecipient {
    final long request, operation;
    final int uid;
    final IBinder token;
    final IBiometricServiceReceiver receiver;
    final boolean background;
    final String message;
    private final Thread before;
    private HostHello.Request asked;
    private boolean over;

    Session(long request, long operation, int uid, IBinder token, IBiometricServiceReceiver receiver, boolean background,
        String message, Thread before) {
      this.request = request;
      this.operation = operation;
      this.uid = uid;
      this.token = token;
      this.receiver = receiver;
      this.background = background;
      this.message = message;
      this.before = before;
    }

    @Override
    public void run() {
      int result = HostHello.FAILED;
      try {
        if (before != null) before.join();  // a canceled one has a few seconds to end
        synchronized (this) {
          if (over) return;
        }
        HostHello.Request started = HostHello.start(message);
        synchronized (this) {
          asked = started;
          if (over && started != null) started.cancel();
        }
        if (started != null) result = started.await();
      } catch (InterruptedException | RuntimeException e) {
        Log.w(TAG, "Windows Hello", e);
        result = HostHello.FAILED;
      }
      int answer = result;
      handler.post(() -> answered(this, answer));
    }

    synchronized void end() {
      over = true;
      if (asked != null) asked.cancel();
    }

    /** BiometricService.ClientDeathReceiver: nobody is left to tell. */
    @Override
    public void binderDied() {
      handler.post(() -> {
        if (current == this) close();
      });
    }

    boolean behind() {
      return !background && !ForegroundUids.top(uid);
    }
  }

  @Override
  public long authenticate(IBinder token, long sessionId, int userId, IBiometricServiceReceiver receiver, String opPackageName,
      PromptInfo promptInfo) {
    checkPermission(userId);
    int uid = Binder.getCallingUid();
    String refused = opPackageName != null && uid >= 10000
        && appOps.noteMode(OP_USE_BIOMETRIC, uid, opPackageName) != AppOpsService.MODE_ALLOWED ? "Denied by app ops: " + opPackageName
        : token == null || receiver == null || opPackageName == null || promptInfo == null
        ? "Unable to authenticate, one or more null arguments"
        : !ForegroundUids.important(uid) ? "Caller is not foreground: " + opPackageName : null;
    if (refused != null) {
      Log.w(TAG, "authenticateFastFail: " + refused);
      if (receiver != null) error(receiver, TYPE_NONE, CANCELED);
      return -1;
    }
    if (promptInfo.requiresTestOrInternalPermission() && !holds(TEST, uid)) enforce(INTERNAL);
    if (promptInfo.requiresInternalPermission()) enforce(INTERNAL);
    if (promptInfo.requiresAdvancedPermission()) enforce(ADVANCED);
    int asked = promptInfo.getAuthenticators();
    checkConfiguration(asked);
    // Utils.combineAuthenticatorBundles.
    int authenticators = asked != 0 ? asked : promptInfo.isDeviceCredentialAllowed() ? DEVICE_CREDENTIAL | BIOMETRIC_WEAK : BIOMETRIC_WEAK;
    long request;
    synchronized (this) {
      request = ++lastRequest;
    }
    handler.post(() -> show(request, sessionId, uid, token, receiver, opPackageName, promptInfo, authenticators));
    return request;
  }

  /** BiometricService.handleAuthenticate. */
  private void show(long request, long operation, int uid, IBinder token, IBiometricServiceReceiver receiver, String packageName,
      PromptInfo prompt, int authenticators) {
    int status = status(authenticators);
    if (status != SUCCESS) {
      error(receiver, modality(authenticators), status);
      return;
    }
    if (current != null) {
      Session replaced = close();
      error(replaced.receiver, TYPE_CREDENTIAL, CANCELED);
    }
    Session session = new Session(request, operation, uid, token, receiver, prompt.isAllowBackgroundAuthentication(),
        message(packageName, prompt), asker);
    try {
      token.linkToDeath(session, 0);
    } catch (RemoteException e) {
      return;
    }
    current = session;
    if (session.behind()) {
      endIfBehind();
      return;
    }
    asker = new Thread(session, "WindowsHello");
    asker.setDaemon(true);
    asker.start();
  }

  /** Who asks, as the prompt of Android shows it, then the texts of the application, a line each. */
  private String message(String packageName, PromptInfo prompt) {
    CharSequence title = prompt.getTitle(), subtitle = prompt.getSubtitle();
    if (prompt.isUseDefaultTitle() && (title == null || title.length() == 0)) title = string("biometric_dialog_default_title");
    if (prompt.isUseDefaultSubtitle()) subtitle = string("screen_lock_dialog_default_subtitle");
    StringBuilder out = new StringBuilder(label(packageName));
    for (CharSequence line : new CharSequence[] {title, subtitle, prompt.getDescription()}) {
      if (line != null && line.length() > 0) out.append('\n').append(line);
    }
    return out.toString();
  }

  private String label(String packageName) {
    try {
      ApplicationInfo info = packages.getApplicationInfo(packageName, 0L, 0);
      // PackageItemInfo.loadLabel, through the package manager of the system context.
      Object label = info == null ? null : Reflect.call(info, "loadLabel", Reflect.call(ActivityThread.currentSystemContext(), "getPackageManager"));
      if (label != null) return label.toString();
    } catch (RuntimeException e) {
      Log.w(TAG, "No label for " + packageName, e);
    }
    return packageName;
  }

  /** The end of a question. A session that is no longer the current one was told already, and gets nothing. */
  private void answered(Session session, int result) {
    if (session != current) return;
    if (session.behind()) {
      endIfBehind();
      return;
    }
    close();
    if (result == HostHello.VERIFIED) {
      DeviceCredential.verified(session.operation);
      try {
        session.receiver.onAuthenticationSucceeded(RESULT_DEVICE_CREDENTIAL);
      } catch (RemoteException e) {
        Log.w(TAG, "The application has died", e);
      }
      return;
    }
    error(session.receiver, TYPE_CREDENTIAL, result == HostHello.CANCELED ? USER_CANCELED
        : result == HostHello.RETRIES_EXHAUSTED ? LOCKOUT
        : result == HostHello.NOT_CONFIGURED ? NO_DEVICE_CREDENTIAL : HW_UNAVAILABLE);
  }

  @Override
  public void cancelAuthentication(IBinder token, String opPackageName, long requestId) {
    checkPermission(Binder.getCallingUid() / 100000);
    if (token == null || opPackageName == null) {
      Log.w(TAG, "Unable to cancel authentication, one or more null arguments");
      return;
    }
    int uid = Binder.getCallingUid();
    handler.post(() -> {
      if (current == null || current.request != requestId || (uid >= 10000 && current.uid != uid)) return;
      error(close().receiver, TYPE_CREDENTIAL, CANCELED);
    });
  }

  /** AuthController.cancelIfOwnerIsNotInForeground: as if the person had left the prompt. */
  private void endIfBehind() {
    if (current != null && current.behind()) error(close().receiver, TYPE_CREDENTIAL, USER_CANCELED);
  }

  /** No answer of Windows to the current session counts from here. */
  private Session close() {
    Session session = current;
    current = null;
    session.token.unlinkToDeath(session, 0);
    session.end();
    return session;
  }

  private static void error(IBiometricServiceReceiver receiver, int modality, int error) {
    long identity = Binder.clearCallingIdentity();
    try {
      receiver.onError(modality, error, 0);
    } catch (RemoteException e) {
      Log.w(TAG, "The application has died", e);
    } finally {
      Binder.restoreCallingIdentity(identity);
    }
  }
}
