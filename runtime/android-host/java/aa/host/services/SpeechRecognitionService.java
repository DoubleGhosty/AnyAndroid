package aa.host.services;

import android.app.IBinderSession;
import android.app.IServiceConnection;
import android.content.AttributionSource;
import android.content.ComponentName;
import android.content.Intent;
import android.content.pm.ResolveInfo;
import android.os.Binder;
import android.os.Bundle;
import android.os.IBinder;
import android.os.RemoteException;
import android.speech.IModelDownloadListener;
import android.speech.IRecognitionListener;
import android.speech.IRecognitionService;
import android.speech.IRecognitionServiceManager;
import android.speech.IRecognitionServiceManagerCallback;
import android.speech.IRecognitionSupportCallback;
import android.speech.SpeechRecognizer;
import java.util.ArrayList;
import java.util.HashMap;
import java.util.List;
import java.util.Map;

/**
 * The "speech_recognition" service: SpeechRecognitionManagerService, its PerUserService and RemoteSpeechRecognitionService
 * (android-17.0.0_r1). Every SpeechRecognizer comes here: the system binds the recognizer that the application names, or that
 * of the setting, and stands between them. The recognizer so gets from the system the right to the microphone while it is not
 * in front, and the chain of who records for whom.
 *
 * <p>The image names no recognizer of its own for createOnDeviceSpeechRecognizer (config_defaultOnDeviceSpeechRecognitionService).
 */
public final class SpeechRecognitionService extends IRecognitionServiceManager.Stub {
  private static final String TAG = "SpeechRecognitionManagerService";
  private static final String MANAGE = "android.permission.MANAGE_SPEECH_RECOGNITION";
  /** Context.BIND_AUTO_CREATE, BIND_INCLUDE_CAPABILITIES, BIND_FOREGROUND_SERVICE. */
  private static final long BIND_AUTO_CREATE = 0x1, BIND_PRIVILEGED = 0x1000 | 0x4000000;
  private static final int MAX_CONNECTIONS_BY_CLIENT = 10, MAX_CLIENTS = 100;
  private static final int MAX_TEMPORARY_MS = 60_000;
  private static final int FLAG_SYSTEM = 1;
  private static final int FIRST_ISOLATED_UID = 90000;

  private final ActivityService activity;
  private final PackageService packages;
  private final PermissionService permissions;
  /** The recognizers bound for each uid. Also the lock of all that follows. */
  private final Map<Integer, List<Remote>> remotes = new HashMap<>();
  private ComponentName temporary;
  private final Runnable resetTemporary = () -> setTemporary(null);

  public SpeechRecognitionService(ActivityService activity, PackageService packages, PermissionService permissions) {
    this.activity = activity;
    this.packages = packages;
    this.permissions = permissions;
  }

  private interface Call {
    void run() throws RemoteException;
  }

  /** Told as the system, not as who called it. */
  private static void tell(Call call) {
    long identity = Binder.clearCallingIdentity();
    try {
      call.run();
    } catch (RemoteException e) {
      System.err.println("W/" + TAG + ": Failed to respond: " + e);
    } finally {
      Binder.restoreCallingIdentity(identity);
    }
  }

  @Override
  public void setTemporaryComponent(ComponentName component) {
    int uid = Binder.getCallingUid();
    if (uid != 0 && uid != 1000 && packages.checkUidPermission(MANAGE, uid) != 0) {
      throw new SecurityException(TAG + ": Neither user " + uid + " nor current process has " + MANAGE + ".");
    }
    SystemBackground.handler().removeCallbacks(resetTemporary);
    setTemporary(component);
    if (component != null) SystemBackground.handler().postDelayed(resetTemporary, MAX_TEMPORARY_MS);
  }

  private void setTemporary(ComponentName component) {
    synchronized (remotes) {
      temporary = component;
    }
  }

  private ComponentName onDevice() {
    synchronized (remotes) {
      if (temporary != null) return temporary;
    }
    android.content.res.Resources system = android.content.res.Resources.getSystem();
    int id = system.getIdentifier("config_defaultOnDeviceSpeechRecognitionService", "string", "android");
    String name = id == 0 ? "" : system.getString(id);
    return name.isEmpty() ? null : ComponentName.unflattenFromString(name);
  }

  @Override
  public void createSession(ComponentName asked, IBinder client, boolean onDevice, IRecognitionServiceManagerCallback callback) {
    int uid = Binder.getCallingUid();
    ComponentName component = onDevice ? onDevice() : asked;
    if (component == null || (!onDevice && uid % 100000 >= FIRST_ISOLATED_UID)) {
      tell(() -> callback.onError(SpeechRecognizer.ERROR_CLIENT));
      return;
    }
    Remote remote = remote(uid, component);
    if (remote == null) {
      tell(() -> callback.onError(SpeechRecognizer.ERROR_TOO_MANY_REQUESTS));
      return;
    }
    Session session = new Session(remote, client);
    try {
      client.linkToDeath(session.death, 0);
    } catch (RemoteException e) {
      session.clientDied();
      return;
    }
    remote.whenConnected(service ->
        tell(() -> {
          if (service) callback.onSuccess(session);
          else callback.onError(SpeechRecognizer.ERROR_CLIENT);
        }));
  }

  /** createService: the one already bound for that uid, or a new one; null when there are too many or it is no recognizer. */
  private Remote remote(int uid, ComponentName component) {
    long identity = Binder.clearCallingIdentity();
    try {
      // Asked of the packages without the lock.
      Long flags = flags(component);
      synchronized (remotes) {
        List<Remote> mine = remotes.computeIfAbsent(uid, k -> new ArrayList<>());
        if (mine.size() >= MAX_CONNECTIONS_BY_CLIENT) {
          System.err.println("W/" + TAG + ": Number of remote services exceeded for uid: " + uid);
          return null;
        }
        for (Remote r : mine) {
          if (!r.component.equals(component)) continue;
          r.sessions++;
          return r;
        }
        if (flags == null) {
          System.err.println("W/" + TAG + ": serviceComponent is not RecognitionService: " + component);
          return null;
        }
        Remote created = new Remote(uid, component, flags);
        created.sessions = 1;
        mine.add(created);
        return created;
      }
    } finally {
      Binder.restoreCallingIdentity(identity);
    }
  }

  /**
   * componentMapsToRecognitionService, or null, and getBindingFlags: a recognizer of the system, or the one of the setting,
   * records without being in front.
   */
  private Long flags(ComponentName component) {
    Intent intent = new Intent("android.speech.RecognitionService").setPackage(component.getPackageName());
    for (Object found : packages.queryIntentServices(intent, null, 0, 0).getList()) {
      android.content.pm.ServiceInfo info = ((ResolveInfo) found).serviceInfo;
      if (info == null || !component.equals(new ComponentName(info.packageName, info.name))) continue;
      boolean privileged = (info.applicationInfo.flags & FLAG_SYSTEM) != 0 || component.equals(activity.chosenRecognizer())
          || component.equals(onDevice());
      return BIND_AUTO_CREATE | (privileged ? BIND_PRIVILEGED : 0);
    }
    return null;
  }

  /** What the SpeechRecognizer of an application talks to. */
  private final class Session extends IRecognitionService.Stub {
    private final Remote remote;
    private final IBinder client;
    private final IBinder.DeathRecipient death = this::clientDied;
    /** Those it started, to cancel them if it dies. */
    private final List<IRecognitionListener> listeners = new ArrayList<>();
    private boolean ended;

    Session(Remote remote, IBinder client) {
      this.remote = remote;
      this.client = client;
    }

    @Override
    public void startListening(Intent intent, IRecognitionListener listener, AttributionSource source) {
      source.enforceCallingUid();
      if (listener == null) return;
      AttributionSource trusted = source;
      if (!permissions.isRegisteredAttributionSource(source.asState())) {
        trusted = source.withToken(permissions.registerAttributionSource(source.asState()));
      }
      synchronized (remotes) {
        listeners.add(listener);
      }
      remote.start(intent, listener, trusted);
    }

    @Override
    public void stopListening(IRecognitionListener listener) {
      remote.stop(listener);
    }

    @Override
    public void cancel(IRecognitionListener listener, boolean isShutdown) {
      remote.cancel(listener, isShutdown);
      if (isShutdown) {
        client.unlinkToDeath(death, 0);
        end();
      }
    }

    private void end() {
      synchronized (remotes) {
        if (ended) return;
        ended = true;
      }
      remote.release();
    }

    @Override
    public void checkRecognitionSupport(Intent intent, AttributionSource source, IRecognitionSupportCallback callback) {
      IRecognitionService service = remote.service();
      tell(() -> {
        if (service == null) callback.onError(SpeechRecognizer.ERROR_SERVER_DISCONNECTED);
        else service.checkRecognitionSupport(intent, source, callback);
      });
    }

    @Override
    public void triggerModelDownload(Intent intent, AttributionSource source, IModelDownloadListener listener) {
      IRecognitionService service = remote.service();
      tell(() -> {
        if (service != null) service.triggerModelDownload(intent, source, listener);
        else if (listener != null) listener.onError(SpeechRecognizer.ERROR_SERVER_DISCONNECTED);
      });
    }

    private void clientDied() {
      List<IRecognitionListener> mine;
      synchronized (remotes) {
        mine = new ArrayList<>(listeners);
      }
      for (IRecognitionListener l : mine) remote.cancel(l, true);
      end();
    }
  }

  private interface Connected {
    void run(boolean there);
  }

  /** RemoteSpeechRecognitionService: a recognizer bound for the applications of a uid. */
  private final class Remote extends IServiceConnection.Stub {
    final int uid;
    final ComponentName component;
    private final long flags;
    private final List<Connected> waiting = new ArrayList<>();
    /** What listens, by the listener of the application. */
    private final Map<IBinder, Client> clients = new HashMap<>();
    private IRecognitionService service;
    private boolean bound;
    private int sessions;

    Remote(int uid, ComponentName component, long flags) {
      this.uid = uid;
      this.component = component;
      this.flags = flags;
    }

    IRecognitionService service() {
      synchronized (remotes) {
        return service;
      }
    }

    void whenConnected(Connected then) {
      boolean bind, there;
      synchronized (remotes) {
        there = service != null;
        if (!there) waiting.add(then);
        bind = !bound;
        bound = true;
      }
      if (there) {
        then.run(true);
      } else if (bind) {
        long identity = Binder.clearCallingIdentity();
        try {
          Intent intent = new Intent("android.speech.RecognitionService").setComponent(component);
          if (activity.activeServices().bindService(intent, null, this, flags) == 0) lost();
        } finally {
          Binder.restoreCallingIdentity(identity);
        }
      }
    }

    @Override
    public void connected(ComponentName name, IBinder binder, IBinderSession session, boolean dead) {
      if (binder == null || dead) {
        lost();
        return;
      }
      List<Connected> told;
      synchronized (remotes) {
        if (!bound) return;
        service = IRecognitionService.Stub.asInterface(binder);
        told = new ArrayList<>(waiting);
        waiting.clear();
      }
      for (Connected c : told) c.run(true);
    }

    /** The recognizer has gone, or never came: the next session binds it again. */
    private void lost() {
      List<Connected> told;
      List<Client> listening;
      synchronized (remotes) {
        told = new ArrayList<>(waiting);
        listening = new ArrayList<>(clients.values());
        waiting.clear();
        clients.clear();
      }
      unbind();
      for (Connected c : told) c.run(false);
      for (Client c : listening) tell(() -> c.listener.onError(SpeechRecognizer.ERROR_SERVER_DISCONNECTED));
    }

    private void unbind() {
      boolean was;
      synchronized (remotes) {
        was = bound;
        bound = false;
        service = null;
        List<Remote> mine = remotes.get(uid);
        if (mine != null) mine.remove(this);
      }
      if (was) activity.activeServices().unbindService(this);
    }

    /** A session has ended: the recognizer is let go with the last one. */
    void release() {
      synchronized (remotes) {
        if (--sessions > 0) return;
      }
      unbind();
    }

    void start(Intent intent, IRecognitionListener listener, AttributionSource source) {
      IRecognitionService to;
      Client client;
      int error = 0;
      synchronized (remotes) {
        to = service;
        client = clients.get(listener.asBinder());
        if (to == null) {
          error = SpeechRecognizer.ERROR_SERVER_DISCONNECTED;
        } else if (client == null && clients.size() >= MAX_CLIENTS) {
          error = SpeechRecognizer.ERROR_RECOGNIZER_BUSY;
        } else if (client != null && client.listening) {
          error = SpeechRecognizer.ERROR_CLIENT;
        } else {
          if (client == null) clients.put(listener.asBinder(), client = new Client(this, listener));
          client.listening = true;
        }
      }
      if (error != 0) {
        int told = error;
        tell(() -> listener.onError(told));
      } else {
        Client started = client;
        tell(() -> to.startListening(intent, started, source));
      }
    }

    void stop(IRecognitionListener listener) {
      IRecognitionService to;
      Client client;
      boolean listening;
      synchronized (remotes) {
        to = service;
        client = clients.get(listener.asBinder());
        listening = client != null && client.listening;
        if (to != null && listening) client.listening = false;
      }
      tell(() -> {
        if (to == null) listener.onError(SpeechRecognizer.ERROR_SERVER_DISCONNECTED);
        else if (!listening) listener.onError(SpeechRecognizer.ERROR_CLIENT);
        else to.stopListening(client);
      });
    }

    /** `shutdown`: the SpeechRecognizer is destroyed. */
    void cancel(IRecognitionListener listener, boolean shutdown) {
      IRecognitionService to;
      Client client;
      synchronized (remotes) {
        to = service;
        client = clients.get(listener.asBinder());
        if (client != null) client.listening = false;
        if (shutdown) clients.remove(listener.asBinder());
      }
      tell(() -> {
        if (to == null) listener.onError(SpeechRecognizer.ERROR_SERVER_DISCONNECTED);
        else if (client != null) to.cancel(client, shutdown);
      });
    }

    void forget(Client client) {
      synchronized (remotes) {
        client.listening = false;
        clients.remove(client.listener.asBinder());
      }
    }
  }

  /** DelegatingListener and ClientState: between the recognizer and the listener of the application. */
  private final class Client extends IRecognitionListener.Stub {
    private final Remote remote;
    final IRecognitionListener listener;
    boolean listening;

    Client(Remote remote, IRecognitionListener listener) {
      this.remote = remote;
      this.listener = listener;
    }

    private void finished() {
      synchronized (remotes) {
        listening = false;
      }
    }

    @Override
    public void onReadyForSpeech(Bundle params) throws RemoteException {
      listener.onReadyForSpeech(params);
    }

    @Override
    public void onBeginningOfSpeech() throws RemoteException {
      listener.onBeginningOfSpeech();
    }

    @Override
    public void onRmsChanged(float rmsdB) throws RemoteException {
      listener.onRmsChanged(rmsdB);
    }

    @Override
    public void onBufferReceived(byte[] buffer) throws RemoteException {
      listener.onBufferReceived(buffer);
    }

    @Override
    public void onEndOfSpeech() throws RemoteException {
      listener.onEndOfSpeech();
    }

    @Override
    public void onError(int error) throws RemoteException {
      remote.forget(this);
      listener.onError(error);
    }

    @Override
    public void onResults(Bundle results) throws RemoteException {
      finished();
      listener.onResults(results);
    }

    @Override
    public void onPartialResults(Bundle results) throws RemoteException {
      listener.onPartialResults(results);
    }

    @Override
    public void onSegmentResults(Bundle results) throws RemoteException {
      listener.onSegmentResults(results);
    }

    @Override
    public void onEndOfSegmentedSession() throws RemoteException {
      finished();
      listener.onEndOfSegmentedSession();
    }

    @Override
    public void onLanguageDetection(Bundle results) throws RemoteException {
      listener.onLanguageDetection(results);
    }

    @Override
    public void onEvent(int eventType, Bundle params) throws RemoteException {
      listener.onEvent(eventType, params);
    }
  }
}
