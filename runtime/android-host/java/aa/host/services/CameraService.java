package aa.host.services;

import aa.host.CameraFacts;
import aa.host.CameraUser;
import aa.host.HostCamera;
import android.content.AttributionSourceState;
import android.content.res.CameraCompatibilityInfo;
import android.hardware.Camera;
import android.hardware.CameraInfo;
import android.hardware.CameraStatus;
import android.hardware.ICameraService;
import android.hardware.ICameraServiceListener;
import android.hardware.camera2.ICameraDeviceCallbacks;
import android.hardware.camera2.ICameraDeviceUser;
import android.hardware.camera2.impl.CameraMetadataNative;
import android.hardware.camera2.impl.CaptureResultExtras;
import android.hardware.camera2.params.SessionConfiguration;
import android.hardware.camera2.utils.ConcurrentCameraIdCombination;
import android.hardware.camera2.utils.SubmitInfo;
import android.os.Binder;
import android.os.IBinder;
import android.os.RemoteException;
import android.os.ServiceSpecificException;
import android.os.SystemClock;
import com.android.internal.app.IAppOpsCallback;
import java.util.ArrayList;
import java.util.Arrays;
import java.util.List;

/**
 * The "media.camera" service, for who may use the camera and when: CameraService and its BasicClient (libcameraservice,
 * android-17.0.0_r1). One camera, "0", the PC's (HostCamera), or none.
 *
 * <p>The pictures do not go through here: a surface has its queue in the process of the application that made it, and it is
 * there that aa.host.CameraDevice gives them. What connectDevice returns is only the right to do so, a {@link Lease}, that
 * aa.host.CameraClient keeps behind the application's back: startStreaming before the first picture, waitUntilIdle after the
 * last one, tearDown when the camera is gone, disconnect at the end. The camera is closed there before the lease is given
 * back. A lease ends by itself when its application leaves the screen, loses the permission, dies, or when another one in
 * front wants the camera.
 *
 * <p>Not done: the switch of the sensors' privacy, the cameras kept for the system, those of a virtual device, the offline
 * sessions, sharing.
 */
public final class CameraService extends ICameraService.Stub {
  /** ICameraService.ERROR_*. */
  private static final int PERMISSION_DENIED = 1, ALREADY_EXISTS = 2, ILLEGAL_ARGUMENT = 3, DISCONNECTED = 4, DISABLED = 6,
      CAMERA_IN_USE = 7, INVALID_OPERATION = 10;
  /** ICameraServiceListener.STATUS_*. */
  private static final int NOT_PRESENT = 0, PRESENT = 1, NOT_AVAILABLE = -2;
  /** ICameraDeviceCallbacks.ERROR_CAMERA_DISCONNECTED, ERROR_CAMERA_DISABLED. */
  private static final int ERROR_DISCONNECTED = 0, ERROR_DISABLED = 6;
  /** AppOpsManager.OP_CAMERA, WATCH_FOREGROUND_CHANGES. */
  private static final int OP_CAMERA = 26, WATCH_FOREGROUND_CHANGES = 1;
  private static final String CAMERA = "android.permission.CAMERA", ID = "0",
      OPEN_CLOSE_LISTENER = "android.permission.CAMERA_OPEN_CLOSE_LISTENER";
  /** Those of connectHelper: an application that has just come in front, the previous client that goes. */
  private static final long ACTIVE_WAIT_MS = 300, ACTIVE_STEP_MS = 50, EVICTION_MS = 3000;

  private static final class Listener {
    ICameraServiceListener remote;
    IBinder.DeathRecipient death;
    boolean openClose;
  }

  private final PackageService packages;
  private final AppOpsService ops;
  private final PermissionCheckerService checker;
  private final List<Listener> listeners = new ArrayList<>();
  /** The lock of all that changes. */
  private final Object lock = new Object();
  private Lease owner;
  private int status;

  public CameraService(PackageService packages, AppOpsService ops, PermissionCheckerService checker) {
    this.packages = packages;
    this.ops = ops;
    this.checker = checker;
    status = HostCamera.present() ? PRESENT : NOT_PRESENT;
    ForegroundUids.listenImportance(() -> tellListeners(l -> l.onCameraAccessPrioritiesChanged()));
  }

  private static ServiceSpecificException error(int code, String message) {
    System.err.println("E/CameraService: " + message);
    return new ServiceSpecificException(code, message);
  }

  // --- who listens ---

  private interface Call {
    void to(ICameraServiceListener l) throws RemoteException;
  }

  /** In their order, on the background thread: a listener may call back. */
  private void tell(boolean openClose, Call call) {
    SystemBackground.handler().post(() -> {
      List<Listener> all;
      synchronized (lock) {
        all = new ArrayList<>(listeners);
      }
      for (Listener l : all) {
        if (openClose && !l.openClose) continue;
        try {
          call.to(l.remote);
        } catch (RemoteException e) {  // dead: its death is told apart
        }
      }
    });
  }

  private void tellListeners(Call call) {
    tell(false, call);
  }

  /** updateStatus; with the lock. */
  private void setStatus(int value) {
    if (status == value) return;
    status = value;
    tellListeners(l -> l.onStatusChanged(value, ID, 0));
  }

  /** onDeviceStatusChanged: a webcam has come or gone. */
  private boolean there() {
    boolean present = HostCamera.present();
    synchronized (lock) {
      if (owner == null) setStatus(present ? PRESENT : NOT_PRESENT);
      return status != NOT_PRESENT;
    }
  }

  @Override
  public CameraStatus[] addListener(ICameraServiceListener listener) {
    if (listener == null) throw error(ILLEGAL_ARGUMENT, "Null listener given to addListener");
    there();
    Listener l = new Listener();
    l.remote = listener;
    l.openClose = holds(OPEN_CLOSE_LISTENER, Binder.getCallingUid());
    l.death = () -> forget(l);
    synchronized (lock) {
      for (Listener other : listeners) {
        if (other.remote.asBinder() == listener.asBinder()) throw error(ALREADY_EXISTS, "Listener already registered");
      }
      try {
        listener.asBinder().linkToDeath(l.death, 0);
      } catch (RemoteException e) {
        throw error(ILLEGAL_ARGUMENT, "Failed to initialize service listener: Broken pipe (-32)");
      }
      listeners.add(l);
      if (status == NOT_PRESENT) return new CameraStatus[0];
      CameraStatus s = new CameraStatus();
      s.cameraId = ID;
      s.status = status;
      s.unavailablePhysicalCameras = new String[0];
      s.clientPackage = l.openClose && owner != null ? owner.packageName() : "";
      return new CameraStatus[] {s};
    }
  }

  private void forget(Listener l) {
    synchronized (lock) {
      listeners.remove(l);
    }
  }

  @Override
  public void removeListener(ICameraServiceListener listener) {
    if (listener == null) throw error(ILLEGAL_ARGUMENT, "Null listener given to removeListener");
    synchronized (lock) {
      for (Listener l : listeners) {
        if (l.remote.asBinder() != listener.asBinder()) continue;
        listener.asBinder().unlinkToDeath(l.death, 0);
        listeners.remove(l);
        return;
      }
    }
    throw error(ILLEGAL_ARGUMENT, "Unregistered listener given to removeListener");
  }

  // --- what the camera is ---

  @Override
  public int getNumberOfCameras(int type, AttributionSourceState attribution, int devicePolicy) {
    return there() ? 1 : 0;
  }

  /** The policy of the default device, and its camera. */
  private void checkId(String cameraId, AttributionSourceState attribution, int devicePolicy) {
    if (devicePolicy != 0) throw error(ILLEGAL_ARGUMENT, "Invalid device policy associated with context");
    if (attribution != null && attribution.deviceId != 0) {
      throw error(ILLEGAL_ARGUMENT, "Camera " + cameraId + ": Invalid camera id for device id " + attribution.deviceId);
    }
  }

  @Override
  public CameraInfo getCameraInfo(int cameraId, CameraCompatibilityInfo compatInfo, AttributionSourceState attribution,
      int devicePolicy) {
    if (cameraId != 0 || !there()) {
      throw error(ILLEGAL_ARGUMENT, "Unknown camera ID " + cameraId);
    }
    CameraInfo out = new CameraInfo();
    out.info = new Camera.CameraInfo();
    out.info.facing = HostCamera.sensor().front ? 1 : 0;
    out.info.orientation = HostCamera.sensor().orientation;
    out.info.canDisableShutterSound = true;
    return out;
  }

  @Override
  public CameraMetadataNative getCameraCharacteristics(String cameraId, int targetSdkVersion, CameraCompatibilityInfo compatInfo,
      AttributionSourceState attribution, int devicePolicy) {
    checkId(cameraId, attribution, devicePolicy);
    if (!ID.equals(cameraId) || !there()) {
      throw error(ILLEGAL_ARGUMENT, "Unable to retrieve camera characteristics for unknown device " + cameraId
          + ": No such file or directory (-2)");
    }
    return CameraFacts.characteristics(HostCamera.sensor());
  }

  @Override
  public CameraMetadataNative createDefaultRequest(String cameraId, int templateId, AttributionSourceState attribution,
      int devicePolicy) {
    checkId(cameraId, attribution, devicePolicy);
    CameraMetadataNative m = ID.equals(cameraId) && there() ? CameraFacts.defaultRequest(HostCamera.sensor(), templateId) : null;
    if (m == null) {
      throw error(ILLEGAL_ARGUMENT, "Camera " + cameraId + ": Template ID " + templateId
          + " is invalid or not supported: Invalid argument (-22)");
    }
    return m;
  }

  /** What the application's own process answers (aa.host.CameraClient). */
  @Override
  public boolean isSessionConfigurationWithParametersSupported(String cameraId, int targetSdkVersion,
      SessionConfiguration sessionConfiguration, AttributionSourceState attribution, int devicePolicy) {
    throw error(INVALID_OPERATION, "isSessionConfigurationWithParametersSupported");
  }

  @Override
  public ConcurrentCameraIdCombination[] getConcurrentCameraIds() {
    return new ConcurrentCameraIdCombination[0];
  }

  @Override
  public String getLegacyParameters(int cameraId) {
    throw error(INVALID_OPERATION, "getLegacyParameters");
  }

  @Override
  public boolean isHiddenPhysicalCamera(String cameraId) {
    return false;
  }

  // --- the lamp it does not have ---

  private ServiceSpecificException noFlash(String cameraId) {
    if (!ID.equals(cameraId) || !there()) {
      return error(ILLEGAL_ARGUMENT, "Camera ID \"" + cameraId + "\" is a not valid camera ID");
    }
    return error(ILLEGAL_ARGUMENT, "Camera \"" + cameraId + "\" does not have a flash unit");
  }

  @Override
  public void setTorchMode(String cameraId, boolean enabled, IBinder clientBinder, AttributionSourceState attribution,
      int devicePolicy) {
    checkId(cameraId, attribution, devicePolicy);
    if (enabled && clientBinder == null) throw error(ILLEGAL_ARGUMENT, "Torch client Binder is null");
    throw noFlash(cameraId);
  }

  @Override
  public void turnOnTorchWithStrengthLevel(String cameraId, int strengthLevel, IBinder clientBinder,
      AttributionSourceState attribution, int devicePolicy) {
    checkId(cameraId, attribution, devicePolicy);
    if (clientBinder == null) throw error(ILLEGAL_ARGUMENT, "Torch client Binder is null");
    throw noFlash(cameraId);
  }

  @Override
  public int getTorchStrengthLevel(String cameraId, AttributionSourceState attribution, int devicePolicy) {
    checkId(cameraId, attribution, devicePolicy);
    throw noFlash(cameraId);
  }

  // --- opening it ---

  private boolean holds(String permission, int uid) {
    return uid == 0 || uid % 100000 == 1000 || packages.checkUidPermission(permission, uid) == 0;
  }

  /** AttributionAndPermissionUtils: the caller's own uid, unless it is the system, and a package of that uid. */
  private AttributionSourceState validated(AttributionSourceState s) {
    AttributionSourceState out = s != null ? s : new AttributionSourceState();
    int uid = Binder.getCallingUid();
    boolean trusted = uid == 0 || uid % 100000 == 1000;
    if (!trusted || out.uid < 0) {
      out.uid = uid;
      out.pid = Binder.getCallingPid();
    }
    if (!trusted) out.next = new AttributionSourceState[0];
    String[] names = packages.getPackagesForUid(out.uid);
    if (names != null && names.length > 0 && !Arrays.asList(names).contains(out.packageName)) out.packageName = names[0];
    if (out.token == null) out.token = new Binder();
    return out;
  }

  /** UidPolicy::isUidActive: in front, or a foreground service; an application that starts is given a moment. */
  private static boolean waitUntilActive(int uid) {
    for (long waited = 0; !ForegroundUids.important(uid); waited += ACTIVE_STEP_MS) {
      if (waited >= ACTIVE_WAIT_MS) return false;
      SystemClock.sleep(ACTIVE_STEP_MS);
    }
    return true;
  }

  /** ClientPriority: the lower the stronger. */
  private static int priority(int uid, int oomScoreOffset) {
    return (ForegroundUids.top(uid) ? 0 : ForegroundUids.important(uid) ? 200 : 900) + oomScoreOffset;
  }

  /** connectHelper, validateConnectLocked and handleEvictionsLocked. */
  @Override
  public ICameraDeviceUser connectDevice(ICameraDeviceCallbacks callbacks, String cameraId, int oomScoreOffset,
      int targetSdkVersion, CameraCompatibilityInfo compatInfo, AttributionSourceState attribution, int devicePolicy,
      boolean sharedMode) {
    checkId(cameraId, attribution, devicePolicy);
    if (oomScoreOffset < 0) {
      throw error(ILLEGAL_ARGUMENT, "Cannot increase the priority of a client " + attribution.packageName + " pid "
          + Binder.getCallingPid() + " for camera id " + cameraId);
    }
    AttributionSourceState client = validated(attribution);
    String caller = "Caller \"" + client.packageName + "\" (PID " + client.pid + ", UID " + client.uid + ") cannot open camera \""
        + cameraId + "\" ";
    if (callbacks == null) throw error(ILLEGAL_ARGUMENT, caller + "without callbacks");
    if (!holds(CAMERA, client.uid)) throw error(PERMISSION_DENIED, caller + "without camera permission");
    if (!waitUntilActive(client.uid)) {
      throw error(DISABLED, caller + "from background (calling UID " + client.uid + ")");
    }
    if (!ID.equals(cameraId) || !there()) {
      throw error(DISCONNECTED, "No camera device with ID \"" + cameraId + "\" currently available");
    }
    if (sharedMode) throw error(ILLEGAL_ARGUMENT, "camera device sharing not supported for camera ID \"" + cameraId + "\"");
    Lease lease = new Lease(callbacks, client, priority(client.uid, oomScoreOffset), oomScoreOffset);
    long until = SystemClock.elapsedRealtime() + EVICTION_MS;
    while (true) {
      Lease evicted;
      synchronized (lock) {
        if (owner == null) {
          int mode = client.uid == 0 || client.uid % 100000 == 1000 ? AppOpsService.MODE_ALLOWED
              : ops.checkOperation(OP_CAMERA, client.uid, client.packageName);
          if (mode == AppOpsService.MODE_ERRORED) throw error(PERMISSION_DENIED, caller + "without camera permission");
          if (mode != AppOpsService.MODE_ALLOWED) throw error(DISABLED, caller + "due to device policy");
          lease.death = lease::release;
          try {
            callbacks.asBinder().linkToDeath(lease.death, 0);
          } catch (RemoteException e) {
            throw error(DISCONNECTED, caller + ": the client is dead");
          }
          owner = lease;
          setStatus(NOT_AVAILABLE);
          String name = client.packageName;
          tell(true, l -> l.onCameraOpened(ID, name, 0));
          return lease;
        }
        // The one in front now, not when it opened it.
        if (priority(owner.client.uid, owner.oomScoreOffset) < lease.priority) {
          throw error(CAMERA_IN_USE, "Higher-priority client using camera, ID \"" + cameraId + "\" currently unavailable");
        }
        evicted = owner;
      }
      // Its process closes the camera before it gives the lease back: only then can another one open it.
      evicted.end(ERROR_DISCONNECTED);
      if (!evicted.awaitRelease(until - SystemClock.elapsedRealtime())) evicted.release();
    }
  }

  /** The right of one client to the camera. */
  private final class Lease extends CameraUser {
    final ICameraDeviceCallbacks callbacks;
    final AttributionSourceState client;
    final int priority, oomScoreOffset;
    IBinder.DeathRecipient death;
    private IAppOpsCallback modes;
    private boolean released, ending;

    Lease(ICameraDeviceCallbacks callbacks, AttributionSourceState client, int priority, int oomScoreOffset) {
      this.callbacks = callbacks;
      this.client = client;
      this.priority = priority;
      this.oomScoreOffset = oomScoreOffset;
    }

    String packageName() {
      return client.packageName;
    }

    private boolean system() {
      return client.uid == 0 || client.uid % 100000 == 1000;
    }

    /** checkPermissionsForCameraForStartDataDelivery's chain: the client behind the camera server. */
    private AttributionSourceState chain() {
      AttributionSourceState server = new AttributionSourceState();
      server.uid = 1047;  // Process.CAMERASERVER_UID
      server.pid = android.os.Process.myPid();
      server.token = client.token;
      server.next = new AttributionSourceState[] {client};
      return server;
    }

    private void checkCaller() {
      if (Binder.getCallingUid() != client.uid && Binder.getCallingUid() % 100000 != 1000) {
        throw error(PERMISSION_DENIED, "the camera is another client's");
      }
    }

    /** startCameraStreamingOps: pictures may come from now on. */
    @Override
    public SubmitInfo startStreaming(int[] streams, int[] surfaces) {
      checkCaller();
      synchronized (lock) {
        if (released || ending) throw error(DISCONNECTED, "Camera device no longer alive");
        if (modes != null || system()) return new SubmitInfo();
        int permitted = checker.checkPermission(CAMERA, chain(), "start using camera " + ID, true, true, true, OP_CAMERA);
        if (permitted != PermissionCheckerService.PERMISSION_GRANTED) {
          SystemBackground.handler().post(() -> end(ERROR_DISABLED));
          throw error(permitted == PermissionCheckerService.PERMISSION_HARD_DENIED ? PERMISSION_DENIED : DISABLED,
              "Camera " + ID + ": Access for \"" + client.packageName + "\" has been restricted");
        }
        modes = new IAppOpsCallback.Stub() {
          @Override
          public void opChanged(int op, int uid, String packageName, String persistentDeviceId) {
            if (op == OP_CAMERA) SystemBackground.handler().post(Lease.this::checkOp);
          }
        };
        ops.startWatchingModeWithFlags(OP_CAMERA, client.packageName, WATCH_FOREGROUND_CHANGES, modes);
      }
      checkOp();  // what changed before it was watched
      return new SubmitInfo();
    }

    /** finishCameraStreamingOps: the camera is closed. */
    @Override
    public void waitUntilIdle() {
      checkCaller();
      synchronized (lock) {
        finish();
      }
    }

    private void finish() {
      if (modes == null) return;
      ops.stopWatchingMode(modes);
      modes = null;
      checker.finishDataDelivery(OP_CAMERA, chain(), true);
    }

    /** opChanged: refused for good, or no longer on the screen. */
    private void checkOp() {
      synchronized (lock) {
        if (released || ending || modes == null) return;
      }
      if (ops.checkOperation(OP_CAMERA, client.uid, client.packageName) != AppOpsService.MODE_ALLOWED) end(ERROR_DISABLED);
    }

    /** block, and notifyError of an eviction: the client closes the camera, then gives the lease back. */
    void end(int reason) {
      synchronized (lock) {
        if (released || ending) return;
        ending = true;
      }
      try {
        callbacks.onDeviceError(reason, new CaptureResultExtras(-1, -1, -1, -1, -1, -1, -1, null, -1, -1, -1, false, 0));
      } catch (RemoteException e) {
        release();
        return;
      }
      SystemBackground.handler().postDelayed(this::release, EVICTION_MS);
    }

    boolean awaitRelease(long ms) {
      long until = SystemClock.elapsedRealtime() + ms;
      synchronized (lock) {
        while (!released) {
          long left = until - SystemClock.elapsedRealtime();
          if (left <= 0) return false;
          try {
            lock.wait(left);
          } catch (InterruptedException e) {
            return false;
          }
        }
        return true;
      }
    }

    void release() {
      synchronized (lock) {
        if (released) return;
        released = true;
        finish();
        callbacks.asBinder().unlinkToDeath(death, 0);
        if (owner == this) {
          owner = null;
          setStatus(HostCamera.present() ? PRESENT : NOT_PRESENT);
          tell(true, l -> l.onCameraClosed(ID, 0));
        }
        lock.notifyAll();
      }
    }

    @Override
    public void disconnect() {
      checkCaller();
      release();
    }

    /** The camera went away while it was open: asked again, not believed. */
    @Override
    public void tearDown(int streamId) {
      checkCaller();
      HostCamera.gone();
    }
  }
}
