package aa.host;

import android.content.AttributionSourceState;
import android.hardware.CameraStatus;
import android.hardware.ICameraService;
import android.hardware.ICameraServiceListener;
import android.hardware.camera2.CameraMetadataInfo;
import android.hardware.camera2.ICameraDeviceCallbacks;
import android.hardware.camera2.impl.CameraMetadataNative;
import android.hardware.camera2.impl.CaptureResultExtras;
import android.hardware.camera2.impl.PhysicalCaptureResultInfo;
import android.hardware.camera2.params.OutputConfiguration;
import android.hardware.camera2.utils.SubmitInfo;
import android.os.RemoteException;
import android.os.ServiceSpecificException;
import android.view.Surface;
import java.util.ArrayList;
import java.util.HashMap;
import java.util.HashSet;
import java.util.List;
import java.util.Map;
import java.util.Set;

/**
 * An open camera of native code: what libcamera2ndk (camera2ndk_native.cpp) asks of {@link CameraDevice}, and the callbacks
 * back. Each call answers its value, or FAILED + the error of the service; one at a time, under the lock of the native device.
 */
final class NativeCamera extends ICameraDeviceCallbacks.Stub {
  /** The errors are those of ICameraService, or this one for an exception of another kind. */
  private static final long FAILED = Long.MIN_VALUE;
  private static final int OTHER = 1000;
  private static final int ERROR_BUFFER = 5;

  private interface Work {
    long run() throws RemoteException;
  }

  private static long answer(Work work) {
    try {
      return work.run();
    } catch (ServiceSpecificException e) {
      return FAILED + e.errorCode;
    } catch (RemoteException | RuntimeException e) {
      System.err.println("E/NdkCameraDevice: " + e);
      return FAILED + OTHER;
    }
  }

  private static int targetSdk() {
    Object application = Reflect.callStatic(Reflect.type("android.app.ActivityThread"), "currentApplication");
    Object info = application == null ? null : Reflect.call(application, "getApplicationInfo");
    return info == null ? android.os.Build.VERSION.SDK_INT : (Integer) Reflect.get(info, "targetSdkVersion");
  }

  private static AttributionSourceState caller() {
    return AudioInput.attribution(null);
  }

  // --- the manager ---

  static long characteristics(String id, CameraMetadataNative out) {
    return answer(() -> {
      out.swap(CameraClient.get().getCameraCharacteristics(id, targetSdk(), null, caller(), 0));
      return 0;
    });
  }

  /** The cameras there are, "status id" each; from now on nativeStatus tells their changes. Null: no service. */
  static String watch() {
    StringBuilder all = new StringBuilder();
    long done = answer(() -> {
      for (CameraStatus s : CameraClient.get().addListener(new Watcher())) {
        all.append(s.status).append(' ').append(s.cameraId).append('\n');
      }
      return 0;
    });
    return done == 0 ? all.toString() : null;
  }

  private static final class Watcher extends ICameraServiceListener.Stub {
    @Override
    public void onStatusChanged(int status, String cameraId, int deviceId) {
      nativeStatus(status, cameraId);
    }

    @Override
    public void onCameraOpened(String cameraId, String clientPackageId, int deviceId) {}

    @Override
    public void onCameraClosed(String cameraId, int deviceId) {}

    @Override
    public void onCameraAccessPrioritiesChanged() {
      nativePriorities();
    }
  }

  // --- the device ---

  private final long self;
  private CameraDevice device;
  /** One Surface for each native one, for as long as a stream has it: the device knows them by identity. */
  private final Map<Long, Surface> surfaces = new HashMap<>();
  private final Map<Integer, Set<Long>> used = new HashMap<>();
  /** What is given before createStream, updateStream, supported or submit. */
  private final List<OutputConfiguration> outputs = new ArrayList<>();
  private final List<Set<Long>> given = new ArrayList<>();
  private final List<CameraMetadataNative> settings = new ArrayList<>();
  private final List<int[]> streamIds = new ArrayList<>(), surfaceIds = new ArrayList<>();
  private long lastFrame;

  NativeCamera(long self) {
    this.self = self;
  }

  long open(String id) {
    return answer(() -> {
      device = (CameraDevice) CameraClient.get().connectDevice(this, id, 0, targetSdk(), null, caller(), 0, false);
      return 0;
    });
  }

  long close() {
    return answer(() -> {
      if (device != null) device.disconnect();
      used.clear();
      prune();
      return 0;
    });
  }

  long defaultRequest(int template, CameraMetadataNative out) {
    return answer(() -> {
      out.swap(device.createDefaultRequest(template));
      return 0;
    });
  }

  private void prune() {
    outputs.clear();
    given.clear();
    Set<Long> all = new HashSet<>();
    for (Set<Long> of : used.values()) all.addAll(of);
    for (var i = surfaces.entrySet().iterator(); i.hasNext();) {
      Map.Entry<Long, Surface> e = i.next();
      if (all.contains(e.getKey())) continue;
      e.getValue().release();
      i.remove();
    }
  }

  /** The native surfaces of an output, the first one its own. */
  long addOutput(long[] of, boolean shared, String physicalId) {
    return answer(() -> {
      OutputConfiguration c = null;
      Set<Long> all = new HashSet<>();
      for (long s : of) {
        Surface surface = surfaces.get(s);
        if (surface == null) {
          surface = nativeSurface(s);
          if (surface == null) throw new ServiceSpecificException(3 /* ERROR_ILLEGAL_ARGUMENT */, "Surface is NULL");
          surfaces.put(s, surface);
        }
        all.add(s);
        if (c == null) {
          c = new OutputConfiguration(surface);
          if (shared) c.enableSurfaceSharing();
          if (!physicalId.isEmpty()) c.setPhysicalCameraId(physicalId);
        } else {
          c.addSurface(surface);
        }
      }
      outputs.add(c);
      given.add(all);
      return 0;
    });
  }

  /** Nothing of what addOutput gave is kept. */
  long forgetOutputs() {
    prune();
    return 0;
  }

  long supported() {
    return answer(() -> device.supports(outputs) ? 1 : 0);
  }

  long beginConfigure() {
    return answer(() -> {
      device.beginConfigure();
      return 0;
    });
  }

  long createStream() {
    return answer(() -> {
      int id = device.createStream(outputs.get(0));
      used.put(id, given.get(0));
      return id;
    });
  }

  long updateStream(int id) {
    return answer(() -> {
      device.updateOutputConfiguration(id, outputs.get(0));
      used.put(id, given.get(0));
      return 0;
    });
  }

  long deleteStream(int id) {
    return answer(() -> {
      device.deleteStream(id);
      used.remove(id);
      prune();
      return 0;
    });
  }

  long endConfigure(CameraMetadataNative parameters) {
    return answer(() -> {
      device.endConfigure(0 /* NORMAL_MODE */, parameters, 0);
      return 0;
    });
  }

  long prepare(int id) {
    return answer(() -> {
      device.prepare(id);
      return 0;
    });
  }

  long addRequest(CameraMetadataNative of, int[] streams, int[] places) {
    settings.add(of);
    streamIds.add(streams);
    surfaceIds.add(places);
    return 0;
  }

  /** The number of the sequence; its last frame is that of lastFrame. */
  long submit(boolean repeating) {
    try {
      return answer(() -> {
        SubmitInfo info = device.submitAll(settings, streamIds, surfaceIds, repeating);
        lastFrame = info.getLastFrameNumber();
        return info.getRequestId();
      });
    } finally {
      settings.clear();
      streamIds.clear();
      surfaceIds.clear();
    }
  }

  long lastFrame() {
    return lastFrame;
  }

  long cancelRequest(int id) {
    return answer(() -> device.cancelRequest(id));
  }

  long flush() {
    return answer(() -> device.flush());
  }

  long waitUntilIdle() {
    return answer(() -> {
      device.waitUntilIdle();
      return 0;
    });
  }

  // --- the callbacks ---

  @Override
  public void onDeviceError(int errorCode, CaptureResultExtras e) {
    nativeError(self, errorCode, e.getRequestId(), e.getSubsequenceId(), e.getFrameNumber(),
        errorCode == ERROR_BUFFER ? e.getErrorStreamId() : -1);
  }

  @Override
  public void onDeviceIdle() {
    nativeIdle(self);
  }

  @Override
  public void onCaptureStarted(CaptureResultExtras e, long timestamp) {
    nativeStarted(self, e.getRequestId(), e.getSubsequenceId(), e.getFrameNumber(), e.getLastCompletedRegularFrameNumber(), timestamp);
  }

  @Override
  public void onResultReceived(CameraMetadataInfo result, CaptureResultExtras e, PhysicalCaptureResultInfo[] physicalResults) {
    CameraMetadataNative m = result.getMetadata();
    nativeResult(self, e.getRequestId(), e.getSubsequenceId(), e.getFrameNumber(), m.getMetadataPtr());
    java.lang.ref.Reference.reachabilityFence(m);
  }

  @Override
  public void onPrepared(int streamId) {
    nativePrepared(self, streamId);
  }

  @Override
  public void onRepeatingRequestError(long lastFrameNumber, int repeatingRequestId) {
    nativeRepeatingError(self, lastFrameNumber, repeatingRequestId);
  }

  @Override
  public void onRequestQueueEmpty() {}

  @Override
  public void onClientSharedAccessPriorityChanged(boolean primaryClient) {}

  private static native void nativeStatus(int status, String id);

  private static native void nativePriorities();

  /** Another Surface over a native one; null once it is gone. */
  private static native Surface nativeSurface(long surface);

  private static native void nativeError(long self, int code, int sequence, int burst, long frame, int stream);

  private static native void nativeIdle(long self);

  private static native void nativeStarted(long self, int sequence, int burst, long frame, long completed, long timestamp);

  private static native void nativeResult(long self, int sequence, int burst, long frame, long metadata);

  private static native void nativePrepared(long self, int stream);

  private static native void nativeRepeatingError(long self, long lastFrame, int sequence);
}
