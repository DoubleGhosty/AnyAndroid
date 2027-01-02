package aa.host.services;

import android.app.IBinderSession;
import android.app.IServiceConnection;
import android.content.ComponentName;
import android.content.Intent;
import android.os.Binder;
import android.os.IBinder;
import android.os.RemoteException;
import android.speech.tts.ITextToSpeechManager;
import android.speech.tts.ITextToSpeechSession;
import android.speech.tts.ITextToSpeechSessionCallback;
import android.speech.tts.TextToSpeech;

/**
 * The "texttospeech" service: TextToSpeechManagerService and its PerUserService (android-17.0.0_r1), which bind a speech engine
 * for the platform's own TextToSpeech (its hidden constructor, SystemConnection). An application binds the engine itself
 * (DirectConnection) and never comes here.
 */
public final class TextToSpeechService extends ITextToSpeechManager.Stub {
  /** Context.BIND_AUTO_CREATE, BIND_FOREGROUND_SERVICE, BIND_SCHEDULE_LIKE_TOP_APP. */
  private static final long BIND_FLAGS = 0x1 | 0x4000000 | 0x80000;

  private final ActivityService activity;

  public TextToSpeechService(ActivityService activity) {
    this.activity = activity;
  }

  @Override
  public void createSession(String engine, ITextToSpeechSessionCallback callback) {
    if (engine == null) {
      tell(() -> callback.onError("Engine cannot be null"));
      return;
    }
    // The system sees every engine, whoever asks.
    long identity = Binder.clearCallingIdentity();
    try {
      Session session = new Session(callback);
      Intent intent = new Intent(TextToSpeech.Engine.INTENT_ACTION_TTS_SERVICE).setPackage(engine);
      if (activity.activeServices().bindService(intent, null, session, BIND_FLAGS) == 0) {
        tell(() -> callback.onError("Failed creating TTS session"));
      }
    } finally {
      Binder.restoreCallingIdentity(identity);
    }
  }

  private interface Call {
    void run() throws RemoteException;
  }

  private static void tell(Call call) {
    try {
      call.run();
    } catch (RemoteException e) {
      System.err.println("I/TextToSpeechManagerPerUserService: Failed running callback method: " + e);
    }
  }

  /** TextToSpeechSessionConnection. */
  private final class Session extends IServiceConnection.Stub {
    private final ITextToSpeechSessionCallback callback;
    private boolean connected, ended;

    Session(ITextToSpeechSessionCallback callback) {
      this.callback = callback;
    }

    @Override
    public void connected(ComponentName name, IBinder service, IBinderSession session, boolean dead) {
      if (service == null || dead) {
        boolean was;
        synchronized (this) {
          was = connected;
        }
        if (!was) tell(() -> callback.onError("Failed creating TTS session"));
        end();  // the session does not wait for the engine to come back
        return;
      }
      synchronized (this) {
        if (ended || connected) return;
        connected = true;
      }
      try {
        callback.onConnected(new ITextToSpeechSession.Stub() {
          @Override
          public void disconnect() {
            end();
          }
        }, service);
        callback.asBinder().linkToDeath(this::end, 0);
      } catch (RemoteException e) {
        end();
      }
    }

    /** unbind, which tells the client that it is disconnected (onServiceConnectionStatusChanged). */
    private void end() {
      boolean tell;
      synchronized (this) {
        if (ended) return;
        ended = true;
        tell = connected;
        connected = false;
      }
      activity.activeServices().unbindService(this);
      if (tell) tell(callback::onDisconnected);
    }
  }
}
