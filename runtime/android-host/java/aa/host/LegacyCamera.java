package aa.host;

import android.content.AttributionSourceState;
import android.content.res.CameraCompatibilityInfo;
import android.graphics.SurfaceTexture;
import android.hardware.Camera;
import android.hardware.camera2.CameraMetadataInfo;
import android.hardware.camera2.ICameraDeviceCallbacks;
import android.hardware.camera2.impl.CameraMetadataNative;
import android.hardware.camera2.impl.CaptureResultExtras;
import android.hardware.camera2.impl.PhysicalCaptureResultInfo;
import android.os.Build;
import android.os.Parcel;
import android.os.RemoteException;
import android.os.ServiceSpecificException;
import android.view.Surface;
import java.io.IOException;
import java.util.ArrayDeque;
import java.util.HashMap;
import java.util.Map;

/**
 * An open android.hardware.Camera: its natives (android_hardware_Camera.cpp), which framework_legacy_camera.cpp sends here,
 * and the service's client for them, Camera2Client (libcameraservice, android-17.0.0_r1), over the same {@link CameraDevice}
 * as Camera2. MediaRecorder has it too, as CameraSource (libstagefright): the application's camera once it is unlocked, or one
 * it opens itself.
 *
 * <p>The monitor of the object is held for each call; the camera's thread, for which a call may wait, only takes `lock`.
 */
public final class LegacyCamera extends ICameraDeviceCallbacks.Stub {
  /** CAMERA_MSG_*; CAMERA_ERROR_UNKNOWN, _RELEASED, _DISABLED, _SERVER_DIED. */
  private static final int ERROR = 1, SHUTTER = 2, FOCUS = 4, PREVIEW_FRAME = 0x10, RAW_IMAGE = 0x80, COMPRESSED_IMAGE = 0x100;
  private static final int UNKNOWN = 1, RELEASED = 2, DISABLED = 3, SERVER_DIED = 100;
  /** Parameters::State, in its order. */
  private static final int STOPPED = 1, WAITING = 2, PREVIEW = 3, RECORD = 4, STILL_CAPTURE = 5, VIDEO_SNAPSHOT = 6;
  /** CAMERA_FRAME_CALLBACK_FLAG_*: none, each picture, the next one. */
  private static final int NO_FRAME = 0, EACH_FRAME = 1, ONE_FRAME = 2;
  /** Who may use it: the process that locked it. */
  private static final int NOBODY = 0, APPLICATION = 1, RECORDER = 2;
  private static final int EACCES = 13, NO_STREAM = -1;
  private static final String RELEASED_MESSAGE = "Camera is being used after Camera.release() was called";

  private static final Map<Long, LegacyCamera> OPEN = new HashMap<>();
  private static long last;

  private final HostCamera.Sensor sensor = HostCamera.sensor();
  private final LegacyParameters parameters = new LegacyParameters(sensor);
  /** The WeakReference of the Camera; null for the recorder's own. */
  private final Object weak;
  private CameraDevice device;
  private int owner;

  private int previewStream = NO_STREAM, recordingStream = NO_STREAM;
  private Object previewTarget;
  /** The one made over a SurfaceTexture. */
  private Surface made;
  /** That of an encoder, for a recorder. */
  private Surface film;
  private int orientation;

  private final Object lock = new Object();
  private int state = STOPPED;
  private boolean released;
  /** JNICameraContext: the application's own buffers, and which pictures it wants. */
  private final ArrayDeque<byte[]> buffers = new ArrayDeque<>();
  private boolean manual;
  private int frames = NO_FRAME;

  private LegacyCamera(Object weak, int owner) {
    this.weak = weak;
    this.owner = owner;
  }

  // --- android_hardware_Camera.cpp ---

  static int getNumberOfCameras(Parcel attribution, int devicePolicy) {
    try {
      return CameraClient.get().getNumberOfCameras(0, AudioInput.attribution(attribution), devicePolicy);
    } catch (RemoteException | RuntimeException e) {
      return 0;
    }
  }

  static void getCameraInfo(int cameraId, CameraCompatibilityInfo compat, Parcel attribution, int devicePolicy,
      Camera.CameraInfo out) {
    if (cameraId < 0 || cameraId >= getNumberOfCameras(attribution, devicePolicy)) throw new RuntimeException("Unknown camera ID");
    Camera.CameraInfo info;
    try {
      info = CameraClient.get().getCameraInfo(cameraId, compat, AudioInput.attribution(attribution), devicePolicy).info;
    } catch (RemoteException | ServiceSpecificException e) {
      throw new RuntimeException("Fail to get camera info");
    }
    out.facing = info.facing;
    out.orientation = info.orientation;
    out.canDisableShutterSound = info.canDisableShutterSound;
  }

  private static LegacyCamera connect(Object weak, int owner, int cameraId, CameraCompatibilityInfo compat, Parcel attribution,
      int devicePolicy) {
    AttributionSourceState source = AudioInput.attribution(attribution);
    LegacyCamera c = new LegacyCamera(weak, owner);
    try {
      c.device = (CameraDevice) CameraClient.get().connectDevice(c, String.valueOf(cameraId), 0, Build.VERSION.SDK_INT, compat,
          source, devicePolicy, false);
    } catch (RemoteException | ServiceSpecificException e) {
      System.err.println("W/CameraBase: An error occurred while connecting to camera " + cameraId + ": " + e.getMessage());
      return null;
    }
    return c;
  }

  static int setup(Camera self, Object weak, int cameraId, CameraCompatibilityInfo compat, boolean forceSlowJpegMode,
      Parcel attribution, int devicePolicy) {
    LegacyCamera c = connect(weak, APPLICATION, cameraId, compat, attribution, devicePolicy);
    if (c == null) return -EACCES;
    synchronized (OPEN) {
      OPEN.put(++last, c);
      Reflect.set(self, "mNativeContext", last);
    }
    return 0;
  }

  /** get_native_camera. */
  static LegacyCamera of(Camera self) {
    LegacyCamera c;
    synchronized (OPEN) {
      c = OPEN.get((Long) Reflect.get(self, "mNativeContext"));
    }
    if (c == null) throw new RuntimeException(RELEASED_MESSAGE);
    return c;
  }

  static void release(Camera self) {
    LegacyCamera c;
    synchronized (OPEN) {
      c = OPEN.remove((Long) Reflect.get(self, "mNativeContext"));
      Reflect.set(self, "mNativeContext", 0L);
    }
    if (c != null) c.disconnect();
  }

  static void setPreviewSurface(Camera self, Surface surface) throws IOException {
    if (!of(self).setTarget(surface, APPLICATION)) throw new IOException("setPreviewTexture failed");
  }

  static void setPreviewTexture(Camera self, SurfaceTexture texture) throws IOException {
    LegacyCamera c = of(self);
    if (texture != null && texture.isReleased()) {
      throw new IllegalArgumentException("SurfaceTexture already released in setPreviewTexture");
    }
    if (!c.setTarget(texture, APPLICATION)) throw new IOException("setPreviewTexture failed");
  }

  /** The surface of an Allocation, which has no pictures here. */
  static void setPreviewCallbackSurface(Camera self, Surface surface) throws IOException {
    of(self).setCallbackMode(false, false);
    if (surface != null) throw new IOException("setPreviewCallbackTarget failed");
  }

  static void startPreview(Camera self) {
    if (!of(self).startPreview(APPLICATION)) throw new RuntimeException("startPreview failed");
  }

  static void stopPreview(Camera self) {
    of(self).stopPreview();
  }

  static boolean previewEnabled(Camera self) {
    LegacyCamera c = of(self);
    int state = c.state();
    return state == PREVIEW || state == RECORD || state == VIDEO_SNAPSHOT;
  }

  static void setHasPreviewCallback(Camera self, boolean installed, boolean manualBuffer) {
    of(self).setCallbackMode(installed, manualBuffer);
  }

  static void addCallbackBuffer(Camera self, byte[] buffer, int msgType) {
    LegacyCamera c = of(self);
    if (buffer == null) return;
    synchronized (c.lock) {
      if (msgType == PREVIEW_FRAME) {
        c.buffers.add(buffer);
        // The camera knows again that there is room for the next picture.
        if (c.manual && c.frames == NO_FRAME && c.state != RECORD && c.state != VIDEO_SNAPSHOT) c.frames = EACH_FRAME;
      }  // the raw picture is never given: its callback has null, as from Camera2Client
    }
  }

  static void autoFocus(Camera self) {
    LegacyCamera c = of(self);
    synchronized (c) {
      // A lens that does not move is always in focus.
      if (c.owner != APPLICATION || c.state() < PREVIEW) throw new RuntimeException("autoFocus failed");
      c.device.tell(() -> c.post(FOCUS, 1, 0, null));
    }
  }

  static void cancelAutoFocus(Camera self) {
    if (!of(self).owned()) throw new RuntimeException("cancelAutoFocus failed");
  }

  static void takePicture(Camera self, int msgType) {
    if (!of(self).takePicture()) throw new RuntimeException("takePicture failed");
  }

  static void setParameters(Camera self, String params) {
    if (!of(self).setParameters(params)) throw new RuntimeException("setParameters failed");
  }

  static String getParameters(Camera self) {
    LegacyCamera c = of(self);
    synchronized (c) {
      if (c.owner != APPLICATION) throw new RuntimeException("getParameters failed (empty parameters)");
      return c.parameters.flatten();
    }
  }

  static void reconnect(Camera self) throws IOException {
    if (!of(self).lock(APPLICATION)) throw new IOException("reconnect failed");
  }

  static void lock(Camera self) {
    if (!of(self).lock(APPLICATION)) throw new RuntimeException("lock failed");
  }

  static void unlock(Camera self) {
    LegacyCamera c = of(self);
    synchronized (c) {
      int state = c.state();
      if (c.owner != APPLICATION || state == RECORD || state == VIDEO_SNAPSHOT) throw new RuntimeException("unlock failed");
      c.owner = NOBODY;
    }
  }

  static void setDisplayOrientation(Camera self, int degrees) {
    LegacyCamera c = of(self);
    synchronized (c) {
      if (c.owner != APPLICATION || degrees != 0 && degrees != 90 && degrees != 180 && degrees != 270) {
        throw new RuntimeException("set display orientation failed");
      }
      c.orientation = degrees;
      c.show();
    }
  }

  /** It makes none: nothing to silence. */
  static boolean enableShutterSound(Camera self, boolean enabled) {
    if (!of(self).owned()) throw new RuntimeException("enable shutter sound failed");
    return true;
  }

  static void startSmoothZoom(Camera self, int value) {
    if (!of(self).owned()) throw new RuntimeException("start smooth zoom failed");
  }

  static void stopSmoothZoom(Camera self) {
    if (!of(self).owned()) throw new RuntimeException("stop smooth zoom failed");
  }

  static void startFaceDetection(Camera self, int type) {
    LegacyCamera c = of(self);
    int state = c.state();
    if (!c.owned() || state < PREVIEW || state == STILL_CAPTURE) throw new RuntimeException("start face detection failed");
    throw new IllegalArgumentException("invalid face detection type=" + type);
  }

  static void stopFaceDetection(Camera self) {
    if (!of(self).owned()) throw new RuntimeException("stop face detection failed");
  }

  static void enableFocusMoveCallback(Camera self, int enable) {
    if (!of(self).owned()) throw new RuntimeException("enable focus move callback failed");
  }

  static void setAudioRestriction(Camera self, int mode) {
    try {
      of(self).device.setCameraAudioRestriction(mode);
    } catch (ServiceSpecificException e) {
      throw new RuntimeException("Illegal argument or low-level eror");  // as android_hardware_Camera.cpp writes it
    }
  }

  static int getAudioRestriction(Camera self) {
    try {
      return of(self).device.getGlobalAudioRestriction();
    } catch (ServiceSpecificException e) {
      throw new RuntimeException("Illegal argument or low-level eror");
    }
  }

  // --- Camera2Client ---

  private int state() {
    synchronized (lock) {
      return state;
    }
  }

  private void setState(int to) {
    synchronized (lock) {
      state = to;
    }
  }

  private synchronized boolean owned() {
    return owner == APPLICATION;
  }

  private synchronized boolean lock(int who) {
    if (owner != NOBODY && owner != who) return false;
    owner = who;
    return true;
  }

  private void post(int what, int arg1, int arg2, Object data) {
    synchronized (lock) {
      if (released || weak == null) return;
    }
    Reflect.callStatic(Camera.class, "postEventFromNative", weak, what, arg1, arg2, data);
  }

  /** The camera is closed when it returns. */
  private synchronized void disconnect() {
    synchronized (lock) {
      released = true;
      buffers.clear();
    }
    device.disconnect();
    if (made != null) made.release();
    if (film != null) film.release();
    made = film = null;
  }

  /** setPreviewTarget: a Surface, a SurfaceTexture, or null for none. */
  private synchronized boolean setTarget(Object target, int who) {
    if (owner != who) return false;
    if (target == previewTarget && target != null && state() == PREVIEW) return true;
    int before = state();
    if (before >= RECORD) return false;
    try {
      if (before == PREVIEW) {
        device.drain();
        setState(before = WAITING);
      }
      if (previewStream != NO_STREAM) device.deleteStream(previewStream);
      previewStream = NO_STREAM;
      previewTarget = null;
      if (made != null) made.release();
      made = target instanceof SurfaceTexture ? new Surface((SurfaceTexture) target) : null;
      if (target == null) return true;
      previewStream = device.createStream(made != null ? made : (Surface) target);
      previewTarget = target;
      return before != WAITING || startPreview(who);
    } catch (RuntimeException e) {
      return failed("setPreviewTarget", e);
    }
  }

  private static boolean failed(String what, RuntimeException e) {
    System.err.println("E/Camera2Client: " + what + ": " + e);
    return false;
  }

  /** degToTransform: a front camera is a mirror, turned afterwards. */
  private void show() {
    if (previewStream == NO_STREAM) return;
    int quarter = orientation / 90;
    int transform = sensor.front ? new int[] {1, 5, 2, 6}[quarter] : new int[] {0, 4, 3, 7}[quarter];
    try {
      device.setShown(previewStream, transform, sensor.front ? (360 - orientation) % 360 : orientation, sensor.front);
    } catch (ServiceSpecificException e) {
      failed("setDisplayOrientation", e);  // told by onError
    }
  }

  private synchronized boolean startPreview(int who) {
    if (owner != who) return false;
    int now = state();
    if (now == PREVIEW || now == RECORD || now == VIDEO_SNAPSHOT) return true;
    if (now > PREVIEW) return false;
    if (previewStream == NO_STREAM) {
      setState(WAITING);
      return true;
    }
    try {
      device.setSize(previewStream, parameters.preview[0], parameters.preview[1]);
      show();
      setState(PREVIEW);
      stream();
      return true;
    } catch (RuntimeException e) {
      setState(STOPPED);
      return failed("startPreview", e);
    }
  }

  /** The repeating request of the preview, or of the film with it. */
  private void stream() {
    boolean film = recordingStream != NO_STREAM;
    int[] to = film ? new int[] {previewStream, recordingStream} : new int[] {previewStream};
    device.submit(parameters.settings(film || parameters.recordingHint() ? CameraFacts.RECORD : CameraFacts.PREVIEW), to,
        this::frame, true);
  }

  private synchronized void stopPreview() {
    if (owner != APPLICATION) return;
    try {
      if (state() != WAITING) device.drain();
      dropRecording();
    } catch (RuntimeException e) {
      failed("stopPreview", e);
    }
    setState(STOPPED);
  }

  private void dropRecording() {
    if (recordingStream == NO_STREAM) return;
    int gone = recordingStream;
    recordingStream = NO_STREAM;
    try {
      device.deleteStream(gone);
    } finally {
      film.release();
      film = null;
    }
  }

  private synchronized boolean setParameters(String flat) {
    if (owner != APPLICATION) return false;
    int now = state();
    if (!parameters.set(flat, now >= PREVIEW, now == RECORD)) return false;
    try {
      if (now == PREVIEW || now == RECORD || now == VIDEO_SNAPSHOT) stream();
      return true;
    } catch (RuntimeException e) {
      return failed("setParameters", e);
    }
  }

  private void setCallbackMode(boolean installed, boolean manualBuffer) {
    synchronized (lock) {
      manual = manualBuffer;
      if (!installed || !manualBuffer) buffers.clear();
      boolean recording = state == RECORD || state == VIDEO_SNAPSHOT;  // a film and these do not go together
      frames = !installed || recording ? NO_FRAME : !manualBuffer ? ONE_FRAME : buffers.isEmpty() ? NO_FRAME : EACH_FRAME;
    }
  }

  /** CallbackProcessor and copyAndPost, on the camera's thread. */
  private void frame(long feed, int[] crop, long when) {
    int[] size;
    boolean yv12;
    byte[] into = null;
    synchronized (lock) {
      if (frames == NO_FRAME || state != PREVIEW) return;
      if (frames == ONE_FRAME) frames = NO_FRAME;
      size = parameters.preview;  // does not change while there is a preview
      yv12 = parameters.yv12;
      int bytes = bytes(size[0], size[1], yv12);
      if (manual) {
        into = buffers.poll();
        if (buffers.isEmpty()) frames = NO_FRAME;
        if (into != null && into.length < bytes) {
          System.err.println("E/Camera-JNI: Callback buffer was too small! Expected " + bytes + " bytes, but got " + into.length
              + " bytes!");
          into = null;
        }
        if (into == null && frames == NO_FRAME) return;
      } else {
        into = new byte[bytes];
      }
    }
    if (into != null && !CameraPictures.nativeFrame(feed, crop, size[0], size[1], yv12, into)) return;
    post(PREVIEW_FRAME, 0, 0, into);
  }

  /** android.graphics.ImageFormat: NV21 has no padding, YV12 has rows of 16. */
  private static int bytes(int width, int height, boolean yv12) {
    if (!yv12) return width * height * 3 / 2;
    int stride = (width + 15) / 16 * 16;
    return stride * height + (stride / 2 + 15) / 16 * 16 * (height / 2) * 2;
  }

  private synchronized boolean takePicture() {
    if (owner != APPLICATION) return false;
    int now = state();
    if (now != PREVIEW && now != RECORD) return false;
    boolean film = now == RECORD;
    try {
      if (!film) device.pause();  // the preview keeps the picture taken
      synchronized (lock) {
        state = film ? VIDEO_SNAPSHOT : STILL_CAPTURE;
      }
      CameraMetadataNative settings = parameters.settings(film ? CameraFacts.VIDEO_SNAPSHOT : CameraFacts.STILL_CAPTURE);
      int width = parameters.picture[0], height = parameters.picture[1];
      int[] to = film ? new int[] {previewStream, recordingStream} : new int[] {previewStream};
      device.submit(settings, to, (feed, crop, when) -> {
        device.tell(() -> {
          post(SHUTTER, 0, 0, null);
          post(RAW_IMAGE, 0, 0, null);
        });
        byte[] jpeg = CameraDevice.jpeg(feed, settings, crop, width, height);
        synchronized (lock) {
          // The next one may be asked for from onPictureTaken.
          if (state == STILL_CAPTURE) state = STOPPED;
          if (state == VIDEO_SNAPSHOT) state = RECORD;
        }
        device.tell(() -> post(COMPRESSED_IMAGE, 0, 0, jpeg));
      }, false);
      return true;
    } catch (RuntimeException e) {
      setState(film ? RECORD : STOPPED);
      return failed("takePicture", e);
    }
  }

  // --- CameraSource, for MediaRecorder ---

  /** The camera the recorder opens by itself, whose preview goes to MediaRecorder.setPreviewDisplay; null when it may not. */
  static LegacyCamera openForRecorder(Parcel attribution) {
    return connect(null, RECORDER, 0, null, attribution, 0);
  }

  /**
   * CameraSource::init and startCameraRecording: the pictures go to `encoder` too, one each `interval`
   * nanoseconds at most. An application's camera, which it must have unlocked, is its own again.
   */
  synchronized boolean startRecording(Surface encoder, Surface preview, int width, int height, int frameRate, long interval) {
    if (!lock(RECORDER)) {
      System.err.println("E/CameraSource: the camera is not unlocked");
      return false;
    }
    try {
      int now = state();
      if (!parameters.setVideo(width, height, frameRate, now >= PREVIEW, now == RECORD)) return false;
      if (preview != null && !setTarget(preview, RECORDER)) return false;
      if (now > PREVIEW || !startPreview(RECORDER) || state() != PREVIEW) {
        System.err.println("E/CameraSource: no preview to record");
        return false;
      }
      recordingStream = device.createStream(encoder);
      film = encoder;
      device.setSize(recordingStream, width, height);
      device.setShown(recordingStream, 0, 0, false);
      device.setInterval(recordingStream, interval);
      synchronized (lock) {
        state = RECORD;
        frames = NO_FRAME;
      }
      stream();
      return true;
    } catch (RuntimeException e) {
      return failed("startRecording", e);
    } finally {
      if (weak != null) owner = APPLICATION;
    }
  }

  /** What a film without a pace of its own has. */
  static int frameRate() {
    return HostCamera.sensor().fps;
  }

  /** The preview goes on. */
  synchronized void stopRecording() {
    int now = state();
    if (now == RECORD || now == VIDEO_SNAPSHOT) {
      try {
        device.drain();
        dropRecording();
        setState(PREVIEW);
        stream();
      } catch (RuntimeException e) {
        failed("stopRecording", e);
      }
    }
    if (weak == null) disconnect();
  }

  // --- ICameraDeviceCallbacks ---

  @Override
  public void onDeviceError(int errorCode, CaptureResultExtras resultExtras) {
    switch (errorCode) {
      case 0:  // ERROR_CAMERA_DISCONNECTED
        post(ERROR, RELEASED, 0, null);
        break;
      case 6:  // ERROR_CAMERA_DISABLED
        post(ERROR, DISABLED, 0, null);
        break;
      case 2:  // ERROR_CAMERA_SERVICE
        post(ERROR, SERVER_DIED, 0, null);
        break;
      case 1:  // ERROR_CAMERA_DEVICE
        post(ERROR, UNKNOWN, 0, null);
        break;
      default:  // a request, its result or a buffer: not told
        break;
    }
  }

  @Override
  public void onDeviceIdle() {}

  @Override
  public void onCaptureStarted(CaptureResultExtras resultExtras, long timestamp) {}

  @Override
  public void onResultReceived(CameraMetadataInfo result, CaptureResultExtras resultExtras,
      PhysicalCaptureResultInfo[] physicalResults) {}

  @Override
  public void onPrepared(int streamId) {}

  @Override
  public void onRepeatingRequestError(long lastFrameNumber, int repeatingRequestId) {}

  @Override
  public void onRequestQueueEmpty() {}

  @Override
  public void onClientSharedAccessPriorityChanged(boolean primaryClient) {}
}
