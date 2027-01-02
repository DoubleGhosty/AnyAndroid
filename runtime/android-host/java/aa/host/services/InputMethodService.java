package aa.host.services;

import android.graphics.RectF;
import android.os.IBinder;
import android.os.RemoteException;
import android.os.ResultReceiver;
import android.text.SpannableString;
import android.text.style.BackgroundColorSpan;
import android.text.style.UnderlineSpan;
import android.view.inputmethod.CompletionInfo;
import android.view.inputmethod.CursorAnchorInfo;
import android.view.inputmethod.EditorInfo;
import android.view.inputmethod.ExtractedText;
import com.android.internal.infra.AndroidFuture;
import com.android.internal.inputmethod.IInputMethodClient;
import com.android.internal.inputmethod.IInputMethodSession;
import com.android.internal.inputmethod.IRemoteAccessibilityInputConnection;
import com.android.internal.inputmethod.IRemoteComputerControlInputConnection;
import com.android.internal.inputmethod.IRemoteInputConnection;
import com.android.internal.inputmethod.InputBindResult;
import com.android.internal.inputmethod.InputConnectionCommandHeader;
import com.android.internal.view.IInputMethodManager;
import java.util.HashMap;
import java.util.Map;

/**
 * The "input_method" service (ADR-006 J4): InputMethodManagerService with one input method, that of the PC (bridge.h,
 * HostEditor), which shows nothing on the device. As in IMMS, the client whose window has the focus gets a session with
 * it, and it writes in the editor through the editor's input connection. Keys do not come here: they are those of a
 * hardware keyboard, which the input dispatcher sends to the window.
 */
public final class InputMethodService extends IInputMethodManager.Stub {
  private static final String METHOD_ID = "android/aa.host.InputMethod";
  private static final int START_INPUT_IS_TEXT_EDITOR = 2;  // StartInputFlags.IS_TEXT_EDITOR
  private static final int SUCCESS_WITH_IME_SESSION = 0, SUCCESS_REPORT_WINDOW_FOCUS_ONLY = 4;  // InputBindResult.ResultCode
  private static final int UNBIND_SWITCH_CLIENT = 1;  // UnbindReason.SWITCH_CLIENT
  private static final int TYPE_MASK_CLASS = 0xF, TYPE_CLASS_TEXT = 1, TYPE_MASK_VARIATION = 0xFF0;  // InputType
  private static final int PASSWORD = 0x80, VISIBLE_PASSWORD = 0x90, WEB_PASSWORD = 0xE0;  // its TYPE_TEXT_VARIATION_*
  private static final int CURSOR_UPDATE_IMMEDIATE = 1, CURSOR_UPDATE_MONITOR = 2;  // InputConnection
  private static final int COMPOSING_SPAN = 0x100 | 0x21;  // Spanned.SPAN_COMPOSING | SPAN_EXCLUSIVE_EXCLUSIVE
  private static final int TARGET_COLOR = 0x6633B5E5;  // TextView's highlight

  /** ClientState: a process that has views. */
  private static final class Client {
    final IInputMethodClient client;
    final int displayId;
    Session session;

    Client(IInputMethodClient client, int displayId) {
      this.client = client;
      this.displayId = displayId;
    }
  }

  private static volatile InputMethodService instance;

  /** IMMS.mClientController: the registered clients. */
  private final Map<IBinder, Client> clients = new HashMap<>();
  private final PackageService packages;
  private ImeTrackerService tracker;

  // IMMS's UserData: whose window has the focus, and its editor (null without one that takes text).
  private Client current;
  private IBinder focusedWindow;
  private int sequence;
  private IRemoteInputConnection connection;
  private int connectionSession;
  // The text being composed there: where the selection starts, and the composed text (-1: unknown).
  private boolean composing;
  private int selectionStart, composedAt;

  public InputMethodService(PackageService packages) {
    super(LocalPermissionEnforcer.INSTANCE);
    this.packages = packages;
    instance = this;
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
  public void addClient(IInputMethodClient client, IRemoteInputConnection inputConnection, int selfReportedDisplayId) {
    IBinder binder = client.asBinder();
    synchronized (this) {
      if (clients.putIfAbsent(binder, new Client(client, selfReportedDisplayId)) != null) {
        throw new IllegalStateException("client=" + client + " is already registered");
      }
    }
    try {
      binder.linkToDeath(() -> removeClient(binder), 0);
    } catch (RemoteException e) {
      removeClient(binder);
    }
  }

  /** IMMS.onClientRemoved. */
  private synchronized void removeClient(IBinder binder) {
    Client gone = clients.remove(binder);
    if (gone == null || gone != current) return;
    current = null;
    focusedWindow = null;
    setEditor(null, null, 0);
  }

  /** IMMS.startInputOrWindowGainedFocus: the answer comes through onStartInputResult, with the same sequence. */
  public void startInputOrWindowGainedFocus(int startInputReason, IInputMethodClient client, IBinder windowToken,
      int startInputFlags, int softInputMode, int windowFlags, EditorInfo editorInfo,
      IRemoteInputConnection inputConnection, IRemoteAccessibilityInputConnection remoteAccessibilityInputConnection,
      IRemoteComputerControlInputConnection remoteComputerControlInputConnection, int unverifiedTargetSdkVersion,
      int userId, ResultReceiver imeBackCallbackReceiver, boolean imeRequestedVisible, int startInputSeq) {
    if (client == null) return;
    synchronized (this) {
      Client from = clients.get(client.asBinder());
      if (from == null) throw new IllegalArgumentException("Unknown client " + client.asBinder());
      try {
        InputBindResult withoutEditor = focus(windowToken, startInputFlags, editorInfo != null);
        if (withoutEditor != null) {
          client.onStartInputResult(withoutEditor, startInputSeq);
          return;
        }
        switchTo(from);
        client.onStartInputResult(new InputBindResult(SUCCESS_WITH_IME_SESSION, from.session, null, null, METHOD_ID,
            ++sequence, false), startInputSeq);
        setEditor(inputConnection, editorInfo, 0);
        followCaret();  // the client only tells it once it has its session
      } catch (RemoteException e) {
        // The application is gone (removeClient).
      }
    }
  }

  /** startInputOrWindowGainedFocusInternalLocked: the answer when there is no editor to start, null when there is one. */
  private InputBindResult focus(IBinder windowToken, int startInputFlags, boolean hasEditor) {
    if (windowToken == null) return InputBindResult.NULL;
    if (!InputWindows.isFocused(windowToken)) return InputBindResult.NOT_IME_TARGET_WINDOW;
    boolean sameWindow = focusedWindow == windowToken;
    focusedWindow = windowToken;
    if (hasEditor) return null;
    if (sameWindow && (startInputFlags & START_INPUT_IS_TEXT_EDITOR) != 0) {
      return new InputBindResult(SUCCESS_REPORT_WINDOW_FOCUS_ONLY, null, null, null, null, -1, false);
    }
    if (!sameWindow) setEditor(null, null, 0);
    return InputBindResult.NULL_EDITOR_INFO;
  }

  /** prepareClientSwitchLocked. */
  private void switchTo(Client next) throws RemoteException {
    if (current == next) return;
    if (current != null) {
      try {
        current.client.setActive(false, false);
        current.client.onUnbindMethod(sequence, UNBIND_SWITCH_CLIENT);
      } catch (RemoteException e) {
        // That application is gone.
      }
    }
    next.client.setActive(true, false);
    current = next;
    if (next.session == null) next.session = new Session(next);
  }

  /** The editor the PC's input method writes in from now on; what it was composing is over. */
  private void setEditor(IRemoteInputConnection of, EditorInfo info, int session) {
    // TYPE_NULL: no text, only keys.
    connection = info != null && (info.inputType & TYPE_MASK_CLASS) != 0 ? of : null;
    connectionSession = session;
    composing = false;
    composedAt = -1;
    boolean composes = false;
    if (connection != null) {
      selectionStart = Math.min(info.initialSelStart, info.initialSelEnd);
      int variation = info.inputType & TYPE_MASK_VARIATION;
      composes = (info.inputType & TYPE_MASK_CLASS) == TYPE_CLASS_TEXT && variation != PASSWORD
          && variation != VISIBLE_PASSWORD && variation != WEB_PASSWORD;
    }
    nativeEditorChanged(connection != null, composes);
  }

  private void followCaret() throws RemoteException {
    if (connection == null || !nativeFollowsCaret()) return;
    connection.requestCursorUpdates(new InputConnectionCommandHeader(connectionSession),
        CURSOR_UPDATE_IMMEDIATE | CURSOR_UPDATE_MONITOR, current.displayId, new AndroidFuture<Boolean>());
  }

  /** What an application tells the input method (IInputMethodSessionWrapper). */
  private final class Session extends IInputMethodSession.Stub {
    private final Client owner;

    Session(Client owner) {
      this.owner = owner;
    }

    @Override
    public void updateSelection(int oldSelStart, int oldSelEnd, int newSelStart, int newSelEnd, int candidatesStart,
        int candidatesEnd) {
      synchronized (InputMethodService.this) {
        if (current != owner) return;
        selectionStart = Math.min(newSelStart, newSelEnd);
        if (candidatesStart >= 0) composedAt = candidatesStart;
      }
    }

    @Override
    public void updateCursorAnchorInfo(CursorAnchorInfo info) {
      float x = info.getInsertionMarkerHorizontal(), top = info.getInsertionMarkerTop(), bottom = info.getInsertionMarkerBottom();
      if (Float.isNaN(x) || Float.isNaN(top) || Float.isNaN(bottom)) return;  // out of sight
      CharSequence text = info.getComposingText();
      int characters = text == null ? 0 : text.length(), start = info.getComposingTextStart();
      float[] points = new float[4 + characters * 4];  // the corners of the caret, then of each composed character
      points[0] = points[2] = x;
      points[1] = top;
      points[3] = bottom;
      for (int i = 0; i < characters; i++) {
        RectF bounds = info.getCharacterBounds(start + i);
        points[4 + i * 4] = bounds == null ? x : bounds.left;
        points[5 + i * 4] = bounds == null ? top : bounds.top;
        points[6 + i * 4] = bounds == null ? x : bounds.right;
        points[7 + i * 4] = bounds == null ? bottom : bounds.bottom;
      }
      info.getMatrix().mapPoints(points);  // on the screen
      synchronized (InputMethodService.this) {
        if (current == owner && connection != null) nativeCaretMoved(points);
      }
    }

    /** InputMethodManager.invalidateInput: the application changed the text itself. */
    @Override
    public void invalidateInput(EditorInfo editorInfo, IRemoteInputConnection inputConnection, int sessionId) {
      synchronized (InputMethodService.this) {
        if (current != owner || connection == null || connection.asBinder() != inputConnection.asBinder()) return;
        try {
          if (composing) inputConnection.finishComposingText(new InputConnectionCommandHeader(sessionId));
        } catch (RemoteException e) {
          return;
        }
        setEditor(inputConnection, editorInfo, sessionId);
      }
    }

    @Override
    public void finishInput() {
      synchronized (InputMethodService.this) {
        if (current == owner) setEditor(null, null, 0);
      }
    }

    @Override
    public void updateExtractedText(int token, ExtractedText text) {}

    @Override
    public void viewClicked(boolean focusChanged) {}

    @Override
    public void updateCursor(android.graphics.Rect newCursor) {}

    @Override
    public void displayCompletions(CompletionInfo[] completions) {}

    @Override
    public void appPrivateCommand(String action, android.os.Bundle data) {}

    @Override
    public void finishSession() {}

    @Override
    public void removeImeSurface() {}
  }

  /**
   * What the PC's input method does (input_dispatcher.cpp, in the order of the keys): a text for good (`commit`), or the
   * one being composed, with its caret and the clause being converted. False: no editor takes it. Once the application
   * has made the change, nativeTextDone gets `token`.
   */
  private static boolean hostText(boolean commit, String text, int caret, int targetStart, int targetEnd, int token) {
    InputMethodService service = instance;
    return service != null && service.edit(commit, text, caret, targetStart, targetEnd, token);
  }

  private synchronized boolean edit(boolean commit, String text, int caret, int targetStart, int targetEnd, int token) {
    if (connection == null || !InputWindows.isFocused(focusedWindow)) return false;
    InputConnectionCommandHeader header = new InputConnectionCommandHeader(connectionSession);
    try {
      if (commit) {
        connection.commitText(header, text, 1);
        composing = false;
      } else if (composing || !text.isEmpty()) {
        compose(header, text, caret, targetStart, targetEnd);
      }
      AndroidFuture<Integer> done = new AndroidFuture<>();
      done.whenComplete((mode, error) -> nativeTextDone(token));
      connection.getCursorCapsMode(header, 0, done);
      return true;
    } catch (RemoteException e) {
      return false;  // the application is gone
    }
  }

  private void compose(InputConnectionCommandHeader header, String text, int caret, int targetStart, int targetEnd)
      throws RemoteException {
    if (!composing) composedAt = selectionStart;
    CharSequence shown = text;
    if (targetStart < targetEnd) {
      SpannableString marked = new SpannableString(text);
      marked.setSpan(new UnderlineSpan(), 0, text.length(), COMPOSING_SPAN);
      marked.setSpan(new BackgroundColorSpan(TARGET_COLOR), targetStart, targetEnd, COMPOSING_SPAN);
      shown = marked;
    }
    composing = !text.isEmpty();
    connection.beginBatchEdit(header);
    // A caret at either end is that of setComposingText; inside the text, it takes a selection.
    connection.setComposingText(header, shown, composing && caret == 0 ? 0 : 1);
    if (caret > 0 && caret < text.length() && composedAt >= 0) {
      connection.setSelection(header, composedAt + caret, composedAt + caret);
    }
    if (!composing) connection.finishComposingText(header);
    connection.endBatchEdit(header);
  }

  /** The focused editor is another one, or its text is; `active`: it takes text, `composes`: text being composed too. */
  private static native void nativeEditorChanged(boolean active, boolean composes);

  /** Whether the host wants to know where the caret is. */
  private static native boolean nativeFollowsCaret();

  /** The caret (x, top, x, bottom), then the corners of each composed character, on the screen. */
  private static native void nativeCaretMoved(float[] points);

  private static native void nativeTextDone(int token);
}
