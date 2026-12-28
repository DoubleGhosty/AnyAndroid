package aa.host.services;

import com.android.internal.view.IInputMethodManager;

/**
 * The "input_method" service (ADR-006 J4): InputMethodManagerService without any input method
 * installed. Clients register (addClient) as with IMMS; text reaches views through the input
 * dispatcher's key events, not through an input method.
 */
public final class InputMethodService extends IInputMethodManager.Stub {
  /** IMMS.mClientController: the registered clients. */
  private final java.util.Set<android.os.IBinder> clients = new java.util.HashSet<>();

  private final PackageService packages;
  private ImeTrackerService tracker;

  public InputMethodService(PackageService packages) {
    super(LocalPermissionEnforcer.INSTANCE);
    this.packages = packages;
  }

  /** The tracker of the requests to show or hide the keyboard, once an application makes one. */
  @Override
  public synchronized com.android.internal.inputmethod.IImeTracker getImeTrackerService() {
    if (tracker == null) {
      android.os.HandlerThread thread = new android.os.HandlerThread("ImeTracker");
      thread.start();
      tracker = new ImeTrackerService(packages, new android.os.Handler(thread.getLooper()));
    }
    return tracker;
  }

  /** ClientController.addClient: once per client (IllegalStateException for a second time). */
  public void addClient(com.android.internal.inputmethod.IInputMethodClient client,
      com.android.internal.inputmethod.IRemoteInputConnection inputConnection, int selfReportedDisplayId) {
    synchronized (clients) {
      if (!clients.add(client.asBinder())) {
        throw new IllegalStateException("client=" + client + " is already registered");
      }
    }
  }

  /**
   * startInputOrWindowGainedFocus: no input method is installed, so IMMS answers
   * InputBindResult.NO_IME, through the client's onStartInputResult with the same sequence.
   */
  public void startInputOrWindowGainedFocus(int startInputReason,
      com.android.internal.inputmethod.IInputMethodClient client, android.os.IBinder windowToken,
      int startInputFlags, int softInputMode, int windowFlags, android.view.inputmethod.EditorInfo editorInfo,
      com.android.internal.inputmethod.IRemoteInputConnection inputConnection,
      com.android.internal.inputmethod.IRemoteAccessibilityInputConnection remoteAccessibilityInputConnection,
      com.android.internal.inputmethod.IRemoteComputerControlInputConnection remoteComputerControlInputConnection,
      int unverifiedTargetSdkVersion, int userId, android.os.ResultReceiver imeBackCallbackReceiver,
      boolean imeRequestedVisible, int startInputSeq) {
    if (client == null) return;
    Object noIme = aa.host.Reflect.getStatic(aa.host.Reflect.type("com.android.internal.inputmethod.InputBindResult"),
        "NO_IME");
    aa.host.Reflect.call(client, "onStartInputResult", noIme, startInputSeq);
  }
}
