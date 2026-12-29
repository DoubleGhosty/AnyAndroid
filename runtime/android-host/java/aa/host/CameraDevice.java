package aa.host;

import android.hardware.camera2.CameraMetadataInfo;
import android.hardware.camera2.CaptureRequest;
import android.hardware.camera2.ICameraDeviceCallbacks;
import android.hardware.camera2.ICameraDeviceUser;
import android.hardware.camera2.impl.CameraMetadataNative;
import android.hardware.camera2.impl.CaptureResultExtras;
import android.hardware.camera2.impl.PhysicalCaptureResultInfo;
import android.hardware.camera2.params.OutputConfiguration;
import android.hardware.camera2.params.SessionConfiguration;
import android.hardware.camera2.utils.OutputAndInputStreamIds;
import android.hardware.camera2.utils.SessionConfigurationAndStreamIds;
import android.hardware.camera2.utils.SubmitInfo;
import android.hardware.common.NativeHandle;
import android.hardware.common.fmq.GrantorDescriptor;
import android.hardware.common.fmq.MQDescriptor;
import android.os.ParcelFileDescriptor;
import android.os.RemoteException;
import android.os.ServiceSpecificException;
import android.os.SystemClock;
import android.view.Surface;
import java.util.ArrayDeque;
import java.util.ArrayList;
import java.util.List;
import java.util.TreeMap;
import java.util.concurrent.ExecutorService;
import java.util.concurrent.Executors;

/**
 * An open camera, in the process of the application that has it: CameraDeviceClient and Camera3Device with its request queue
 * (libcameraservice, android-17.0.0_r1), and the HAL under them. Whether it may be open is the affair of CameraService, in
 * the system's process, through the lease it gave.
 *
 * <p>One thread takes the requests one by one, a picture of the sensor for each: onCaptureStarted, the streams, the result.
 * The camera itself opens with the first request and closes half a second after the last one, or with the device. The
 * callbacks are made on a thread of their own, in their order, as Binder's one-way calls are: the application may hold a
 * lock that it waits for.
 */
final class CameraDevice extends CameraUser {
  /** ICameraService.ERROR_*. */
  private static final int PERMISSION_DENIED = 1, ILLEGAL_ARGUMENT = 3, DISCONNECTED = 4, TIMED_OUT = 5, DISABLED = 6,
      INVALID_OPERATION = 10;
  /** ICameraDeviceCallbacks.ERROR_CAMERA_*. */
  private static final int CAMERA_DISCONNECTED = 0, CAMERA_DEVICE = 1, CAMERA_REQUEST = 3, CAMERA_BUFFER = 5, CAMERA_DISABLED = 6;
  private static final int NORMAL_MODE = 0, NO_FRAMES = -1, NO_REQUEST = -1;
  /** OutputConfiguration.MIRROR_MODE_AUTO, _H, _V; NATIVE_WINDOW_TRANSFORM_FLIP_H, _FLIP_V, _ROT_90, _180, _270. */
  private static final int MIRROR_AUTO = 0, MIRROR_H = 2, MIRROR_V = 3, FLIP_H = 1, FLIP_V = 2;
  private static final int[] ROTATIONS = {0, 4, 3, 7};
  /** How wide a size may be to stand for one the application did not choose (SessionConfigurationUtils). */
  private static final int ROUNDING_WIDTH_CAP = 1920;
  private static final Object NO_READERS =
      java.lang.reflect.Array.newInstance(Reflect.type("android.hardware.camera2.impl.MultiResConcurrentReadersStartInfo"), 0);
  private static final long LINGER_MS = 500, IDLE_TIMEOUT_MS = 5000, ROTATION_MS = 200;

  /** Where the pictures of a stream go. */
  private static final class Stream {
    final int id;
    final int mirror;
    final List<Surface> surfaces = new ArrayList<>();
    final List<Long> outputs = new ArrayList<>();
    int format, width, height;
    boolean encoder;
    /** {transform, degrees clockwise, 1 to mirror}: how the old Camera wants it shown, in place of the rules of Camera2. */
    volatile int[] shown;
    /** A film in fast motion takes a picture each so many nanoseconds; when it took the last one. */
    long interval, taken;

    Stream(int id, int mirror) {
      this.id = id;
      this.mirror = mirror;
    }
  }

  private static final class Target {
    final Stream stream;
    final Surface surface;
    final long output;

    /** The surface at this place of the stream now: another one may come before it later. */
    Target(Stream stream, int place) {
      this.stream = stream;
      this.surface = stream.surfaces.get(place);
      this.output = stream.outputs.get(place);
    }
  }

  private static final class Shot {
    CameraMetadataNative settings;
    int requestId, burst;
    boolean repeating;
    final List<Target> targets = new ArrayList<>();
    Taker taker;
  }

  /** Who has the pictures otherwise than by a stream ({@link LegacyCamera}); on the camera's thread. */
  interface Taker {
    void taken(long feed, int[] crop, long when);
  }

  interface Call {
    void run() throws RemoteException;
  }

  private final HostCamera.Sensor sensor = HostCamera.sensor();
  private final ICameraDeviceCallbacks callbacks;
  private final ExecutorService callbackThread = Executors.newSingleThreadExecutor(r -> {
    Thread t = new Thread(r, "CameraCallbacks");
    t.setDaemon(true);
    return t;
  });
  private ICameraDeviceUser lease;

  /** The lock of what follows. */
  private final Object lock = new Object();
  private final TreeMap<Integer, Stream> streams = new TreeMap<>();
  private final ArrayDeque<Shot> pending = new ArrayDeque<>();
  private List<Shot> repeating = new ArrayList<>();
  private int nextStream, nextRequest, streamingRequest = NO_REQUEST;
  private long nextFrame, repeatingLast = NO_FRAMES;
  private long feed;
  private boolean closed, busy, idleTold = true, flushing;
  private Thread thread;
  /** That of the camera's thread, while it is busy. */
  private Shot current;

  /** The camera's thread only. */
  private long lastPicture, lastTaken, lastCompleted = NO_FRAMES;
  private int rotation;
  private long rotationAt;

  CameraDevice(ICameraDeviceCallbacks callbacks) {
    this.callbacks = callbacks;
  }

  private static ServiceSpecificException error(int code, String message) {
    System.err.println("E/CameraDeviceClient: " + message);
    return new ServiceSpecificException(code, message);
  }

  /** What CameraService says to its client. */
  final class LeaseCallbacks extends ICameraDeviceCallbacks.Stub {
    @Override
    public void onDeviceError(int errorCode, CaptureResultExtras resultExtras) {
      // Not on Binder's thread: closing the camera may take a while.
      new Thread(() -> fail(errorCode), "CameraRevoked").start();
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

  void start(ICameraDeviceUser lease) {
    this.lease = lease;
    thread = new Thread(this::loop, "Camera3-0-ReqQ");
    thread.setDaemon(true);
    thread.start();
  }

  /** Said after what was said before, on the thread of the callbacks. */
  void tell(Call call) {
    synchronized (callbackThread) {
      if (callbackThread.isShutdown()) return;
      callbackThread.execute(() -> {
        try {
          call.run();
        } catch (RemoteException e) {  // the application's own process
        }
      });
    }
  }

  private static CaptureResultExtras extras(Shot shot, long frame, int partials, int stream, long completed) {
    CaptureResultExtras e = new CaptureResultExtras(shot == null ? -1 : shot.requestId, shot == null ? -1 : shot.burst, 0, 0,
        frame, partials, stream, null, completed, NO_FRAMES, NO_FRAMES, false, 0);
    // What reading it from a parcel leaves there, and the constructor does not: no multi-resolution reader.
    Reflect.set(e, "multiResConcurrentReadersStartInfo", NO_READERS);
    return e;
  }

  // --- the end ---

  /** The camera is lost: said once the PC's is closed, and nothing is said after. */
  private void fail(int code) {
    synchronized (lock) {
      if (closed) return;
    }
    tell(() -> callbacks.onDeviceError(code, extras(null, NO_FRAMES, 0, -1, NO_FRAMES)));
    close();
  }

  /** Safe from any thread, the camera's too. Returns once the PC's camera is closed, whoever began to close it. */
  private void close() {
    Thread waited;
    synchronized (lock) {
      waited = thread;
      if (!closed) {
        closed = true;
        pending.clear();
        repeating = new ArrayList<>();
        if (feed != 0) CameraPictures.nativeStop(feed);
        lock.notifyAll();
      }
    }
    if (waited != null && waited != Thread.currentThread()) {
      try {
        waited.join(IDLE_TIMEOUT_MS);
      } catch (InterruptedException e) {
        Thread.currentThread().interrupt();
      }
    }
    synchronized (callbackThread) {
      callbackThread.shutdown();  // what is to be told already is
    }
  }

  @Override
  public void disconnect() {
    close();
  }

  private void checkOpen() {
    if (closed) throw error(DISCONNECTED, "Camera device no longer alive");
  }

  // --- the streams ---

  /** createConfiguredSurface: the stream of its first surface, which the others must match. */
  private void addSurface(Stream s, Surface surface) {
    int[] info = surface == null ? null : CameraPictures.nativeDescribe(surface);
    if (info == null) throw error(ILLEGAL_ARGUMENT, "Camera 0: Surface is NULL");
    boolean encoder = info[4] != 0;
    int format = info[0], width = info[1], height = info[2];
    if (format >= 1 && format <= 5) format = CameraFacts.IMPLEMENTATION_DEFINED;
    if (format != CameraFacts.IMPLEMENTATION_DEFINED && format != CameraFacts.YCBCR_420_888 && format != CameraFacts.BLOB) {
      throw error(ILLEGAL_ARGUMENT, String.format("Camera 0: No supported stream configurations with format %#x defined, "
          + "failed to create output stream", format));
    }
    int[] size = nearest(width, height);
    // Only what a window or a texture shows is stretched to its size afterwards.
    boolean exact = size[0] == width && size[1] == height;
    if (!exact && (encoder || format != CameraFacts.IMPLEMENTATION_DEFINED)) {
      throw error(ILLEGAL_ARGUMENT, String.format("Camera 0: no stream of format %#x and size %dx%d", format, width, height));
    }
    if (s.surfaces.isEmpty()) {
      s.format = format;
      s.width = size[0];
      s.height = size[1];
      s.encoder = encoder;
    } else if (size[0] != s.width) {
      throw error(ILLEGAL_ARGUMENT, "Camera 0:Surface width doesn't match: " + size[0] + " vs " + s.width);
    } else if (size[1] != s.height) {
      throw error(ILLEGAL_ARGUMENT, "Camera 0:Surface height doesn't match: " + size[1] + " vs " + s.height);
    } else if (format != s.format) {
      throw error(ILLEGAL_ARGUMENT, "Camera 0:Surface format doesn't match: " + format + " vs " + s.format);
    }
    long output = CameraPictures.nativeOutput(surface);
    if (output == 0) throw error(ILLEGAL_ARGUMENT, "Camera 0: Surface is NULL");
    s.surfaces.add(surface);
    s.outputs.add(output);
  }

  /** roundBufferDimensionNearest. */
  private int[] nearest(int width, int height) {
    int[] best = null;
    long distance = 0;
    for (int[] size : CameraFacts.sizes(sensor)) {
      if (size[0] == width && size[1] == height) return size;
      long dx = size[0] - width, dy = size[1] - height;
      long d = dx * dx + dy * dy;
      if (size[0] <= ROUNDING_WIDTH_CAP && (best == null || d < distance)) {
        best = size;
        distance = d;
      }
    }
    return best != null ? best : new int[] {sensor.width, sensor.height};
  }

  private static void release(Stream s) {
    for (long output : s.outputs) CameraPictures.nativeRelease(output);
    s.outputs.clear();
  }

  /** The stream of a configuration, not yet one of the device's. */
  private Stream make(int id, OutputConfiguration c) {
    if (c.getRotation() != 0) throw error(ILLEGAL_ARGUMENT, "Camera 0: rotation " + c.getRotation() + " is not supported");
    if (c.getPhysicalCameraId() != null && !c.getPhysicalCameraId().isEmpty()) {
      throw error(ILLEGAL_ARGUMENT, "Camera 0: Camera doesn't support physicalCameraId " + c.getPhysicalCameraId() + ".");
    }
    if (c.getDynamicRangeProfile() != 1 /* STANDARD */) {
      throw error(ILLEGAL_ARGUMENT, String.format("Camera 0: Dynamic range profile 0x%x not supported,failed to create output "
          + "stream", c.getDynamicRangeProfile()));
    }
    List<Surface> surfaces = c.getSurfaces();
    if (surfaces.isEmpty() && !c.isDeferredConfiguration()) {
      throw error(ILLEGAL_ARGUMENT, "Camera 0: Surface is NULL");
    }
    Stream s = new Stream(id, c.getMirrorMode());
    try {
      for (Surface surface : surfaces) addSurface(s, surface);
    } catch (RuntimeException e) {
      release(s);
      throw e;
    }
    return s;
  }

  @Override
  public void beginConfigure() {
    synchronized (lock) {
      checkOpen();
    }
  }

  @Override
  public int createStream(OutputConfiguration outputConfiguration) {
    synchronized (lock) {
      checkOpen();
      for (Stream other : streams.values()) {
        for (Surface surface : outputConfiguration.getSurfaces()) {
          if (other.surfaces.contains(surface)) {
            throw error(2 /* ALREADY_EXISTS */, "Camera 0: Surface already has a stream created for it (ID " + other.id + ")");
          }
        }
      }
      Stream s = make(nextStream, outputConfiguration);
      streams.put(nextStream, s);
      return nextStream++;
    }
  }

  @Override
  public void deleteStream(int streamId) {
    synchronized (lock) {
      checkOpen();
      Stream s = streams.get(streamId);
      if (s == null) {
        throw error(ILLEGAL_ARGUMENT, "Camera 0: Invalid stream ID (" + streamId + ") specified, no such stream created yet");
      }
      if (uses(repeating, s)) throw error(INVALID_OPERATION, "Camera 0: stream " + streamId + " is in use");
      await(s);
      streams.remove(streamId);
      release(s);
    }
  }

  /** The requests given are done; with the lock, which it lets go. */
  private void awaitShots() {
    await(null);
  }

  private static boolean uses(Iterable<Shot> shots, Stream s) {
    for (Shot shot : shots) {
      for (Target t : shot.targets) if (t.stream == s) return true;
    }
    return false;
  }

  /** ... or those that have this stream only: a repeating request for other ones may go on. */
  private void await(Stream only) {
    long until = SystemClock.elapsedRealtime() + IDLE_TIMEOUT_MS;
    while (!closed && (only == null ? busy || !pending.isEmpty() : busy && uses(List.of(current), only) || uses(pending, only))) {
      long left = until - SystemClock.elapsedRealtime();
      if (left <= 0) throw error(TIMED_OUT, "Camera 0: Error waiting to drain: Connection timed out (-110)");
      try {
        lock.wait(left);
      } catch (InterruptedException e) {
        Thread.currentThread().interrupt();
        throw error(TIMED_OUT, "Camera 0: interrupted");
      }
    }
    checkOpen();
  }

  /** What android.request.maxNumOutputStreams says. */
  private static boolean fits(Iterable<Stream> all) {
    int processed = 0, stalling = 0;
    for (Stream s : all) {
      if (s.format == CameraFacts.BLOB) {
        stalling++;
      } else {
        processed++;
      }
    }
    return processed <= 3 && stalling <= 1;
  }

  private static void checkMode(int operatingMode) {
    if (operatingMode != NORMAL_MODE) {
      throw error(ILLEGAL_ARGUMENT, "Camera 0: Invalid operating mode " + operatingMode + " requested");
    }
  }

  @Override
  public int[] endConfigure(int operatingMode, CameraMetadataNative sessionParams, long startTimeMs) {
    synchronized (lock) {
      checkOpen();
      checkMode(operatingMode);
      if (!fits(streams.values())) {
        throw error(ILLEGAL_ARGUMENT, "Camera 0: Unsupported set of inputs/outputs provided");
      }
      return new int[0];
    }
  }

  @Override
  public OutputAndInputStreamIds configureStreams(SessionConfigurationAndStreamIds c) {
    synchronized (lock) {
      checkOpen();
      checkMode(c.sessionConfigurationDelta.getSessionType());
      if (c.sessionConfigurationDelta.getInputConfiguration() != null) throw noInput();
      if (c.deletedStreamIds != null) for (int id : c.deletedStreamIds) deleteStream(id);
      List<OutputConfiguration> added = c.sessionConfigurationDelta.getOutputConfigurations();
      OutputAndInputStreamIds out = new OutputAndInputStreamIds();
      out.outputStreamIds = new int[added.size()];
      out.inputStreamId = -1;
      out.offlineStreamIds = new int[0];
      int made = 0;
      try {
        for (; made < added.size(); made++) out.outputStreamIds[made] = createStream(added.get(made));
        endConfigure(NORMAL_MODE, null, 0);
      } catch (RuntimeException e) {
        for (int i = 0; i < made; i++) release(streams.remove(out.outputStreamIds[i]));
        throw e;
      }
      return out;
    }
  }

  private static ServiceSpecificException noInput() {
    return error(ILLEGAL_ARGUMENT, "Camera 0: no input stream");
  }

  @Override
  public boolean isSessionConfigurationSupported(SessionConfiguration sessionConfiguration) {
    return sessionConfiguration.getSessionType() == NORMAL_MODE && sessionConfiguration.getInputConfiguration() == null
        && supports(sessionConfiguration.getOutputConfigurations());
  }

  boolean supports(List<OutputConfiguration> outputs) {
    List<Stream> all = new ArrayList<>();
    try {
      for (OutputConfiguration c : outputs) all.add(make(-1, c));
      return fits(all);
    } catch (ServiceSpecificException e) {
      return false;
    } finally {
      for (Stream s : all) release(s);
    }
  }

  @Override
  public void finalizeOutputConfigurations(int streamId, OutputConfiguration outputConfiguration) {
    updateOutputConfiguration(streamId, outputConfiguration);
  }

  /** The surfaces of a stream that is already there: those it did not have, and no longer those it loses. */
  @Override
  public void updateOutputConfiguration(int streamId, OutputConfiguration outputConfiguration) {
    synchronized (lock) {
      checkOpen();
      Stream s = streams.get(streamId);
      if (s == null) {
        throw error(ILLEGAL_ARGUMENT, "Camera 0: Invalid stream ID (" + streamId + ") specified, no such stream created yet");
      }
      List<Surface> wanted = outputConfiguration.getSurfaces();
      if (wanted.isEmpty()) throw error(ILLEGAL_ARGUMENT, "Camera 0: Surface is NULL");
      if (!wanted.containsAll(s.surfaces)) {
        if (uses(repeating, s)) throw error(ILLEGAL_ARGUMENT, "Camera 0: a surface of stream " + streamId + " is in use");
        await(s);
      }
      for (Surface surface : wanted) if (!s.surfaces.contains(surface)) addSurface(s, surface);
      for (int i = s.surfaces.size() - 1; i >= 0; i--) {
        if (wanted.contains(s.surfaces.get(i))) continue;
        CameraPictures.nativeRelease(s.outputs.remove(i));
        s.surfaces.remove(i);
      }
      // A request names a surface by its place in the configuration.
      List<Long> ordered = new ArrayList<>();
      for (Surface surface : wanted) ordered.add(s.outputs.get(s.surfaces.indexOf(surface)));
      s.surfaces.clear();
      s.surfaces.addAll(wanted);
      s.outputs.clear();
      s.outputs.addAll(ordered);
    }
  }

  @Override
  public void updateOutputConfigurations(int[] streamIds, OutputConfiguration[] outputConfigurations) {
    for (int i = 0; i < streamIds.length; i++) updateOutputConfiguration(streamIds[i], outputConfigurations[i]);
  }

  /** The buffers are made with the pictures: nothing to do ahead. */
  @Override
  public void prepare(int streamId) {
    synchronized (lock) {
      checkOpen();
      if (!streams.containsKey(streamId)) {
        throw error(ILLEGAL_ARGUMENT, "Camera 0: Invalid stream ID (" + streamId + ") specified");
      }
    }
    tell(() -> callbacks.onPrepared(streamId));
  }

  @Override
  public void prepare2(int maxCount, int streamId) {
    prepare(streamId);
  }

  @Override
  public void tearDown(int streamId) {
    synchronized (lock) {
      checkOpen();
    }
  }

  // --- the requests ---

  /** A request whose surfaces are already known by their places. */
  private Shot shot(CameraMetadataNative settings, int[] ids, int[] surfaces) {
    Shot s = new Shot();
    for (int i = 0; i < ids.length; i++) {
      Stream stream = streams.get(ids[i]);
      if (stream == null) {
        throw error(ILLEGAL_ARGUMENT, "Request targets Surface that is not part of current capture session");
      }
      if (surfaces[i] < 0 || surfaces[i] >= stream.surfaces.size()) {
        throw error(ILLEGAL_ARGUMENT, "Request targets Surface has invalid surface index");
      }
      s.targets.add(new Target(stream, surfaces[i]));
    }
    s.settings = settings;
    return s;
  }

  private Shot shot(CaptureRequest request) {
    if (request == null) throw error(ILLEGAL_ARGUMENT, "Empty request list");
    if (request.isReprocess()) {
      throw error(ILLEGAL_ARGUMENT, "No input configured for camera 0 but request is for reprocessing");
    }
    int[] ids = request.getStreamIds(), surfaces = request.getSurfaceIds();
    boolean known = ids != null && ids.length > 0;
    Shot s = shot(request.getNativeCopy(), known ? ids : new int[0], surfaces);
    if (!known) {
      for (Surface surface : request.getTargets()) {
        Target found = null;
        for (Stream stream : streams.values()) {
          int at = stream.surfaces.indexOf(surface);
          if (at >= 0) found = new Target(stream, at);
        }
        if (found == null) {
          throw error(ILLEGAL_ARGUMENT, "Request targets Surface that is not part of current capture session");
        }
        s.targets.add(found);
      }
    }
    return s;
  }

  /** Those of one call, in the order they are taken; with the lock. */
  private SubmitInfo enqueue(List<Shot> shots, boolean streaming) {
    for (int i = 0; i < shots.size(); i++) {
      Shot s = shots.get(i);
      if (s.targets.isEmpty()) throw error(ILLEGAL_ARGUMENT, "Request has no output targets");
      if (s.settings.isEmpty()) throw error(ILLEGAL_ARGUMENT, "Request settings are empty");
      s.requestId = nextRequest;
      s.burst = i;
      s.repeating = streaming;
    }
    long last;
    if (streaming) {
      // setRepeatingRequests: the last frame of the one it replaces.
      last = repeatingLast;
      repeatingLast = NO_FRAMES;
      repeating = shots;
      streamingRequest = nextRequest;
    } else {
      pending.addAll(shots);
      last = nextFrame + pending.size() - 1;
    }
    lock.notifyAll();
    return new SubmitInfo(nextRequest++, last);
  }

  @Override
  public SubmitInfo submitRequest(CaptureRequest request, boolean streaming) {
    return submitRequestList(new CaptureRequest[] {request}, streaming);
  }

  @Override
  public SubmitInfo submitRequestList(CaptureRequest[] requestList, boolean streaming) {
    synchronized (lock) {
      checkOpen();
      if (requestList == null || requestList.length == 0) throw error(ILLEGAL_ARGUMENT, "Empty request list");
      List<Shot> shots = new ArrayList<>();
      for (CaptureRequest request : requestList) shots.add(shot(request));
      return enqueue(shots, streaming);
    }
  }

  /** The same without CaptureRequest ({@link NativeCamera}): of each, its streams and the places of its surfaces there. */
  SubmitInfo submitAll(List<CameraMetadataNative> settings, List<int[]> streamIds, List<int[]> surfaceIds, boolean streaming) {
    synchronized (lock) {
      checkOpen();
      List<Shot> shots = new ArrayList<>();
      for (int i = 0; i < settings.size(); i++) shots.add(shot(settings.get(i), streamIds.get(i), surfaceIds.get(i)));
      return enqueue(shots, streaming);
    }
  }

  @Override
  public long cancelRequest(int requestId) {
    synchronized (lock) {
      checkOpen();
      if (requestId != streamingRequest) {
        throw error(ILLEGAL_ARGUMENT, "Camera 0: Canceling request ID " + requestId + " doesn't match current request ID "
            + streamingRequest);
      }
      return stopRepeating();
    }
  }

  private long stopRepeating() {
    long last = repeatingLast;
    repeatingLast = NO_FRAMES;
    repeating = new ArrayList<>();
    streamingRequest = NO_REQUEST;
    return last;
  }

  @Override
  public long flush() {
    synchronized (lock) {
      checkOpen();
      while (!pending.isEmpty()) {
        Shot s = pending.poll();
        long frame = nextFrame++;
        tell(() -> callbacks.onDeviceError(CAMERA_REQUEST, extras(s, frame, 0, -1, NO_FRAMES)));
      }
      long last = stopRepeating();
      if (busy) {
        flushing = true;
        try {
          awaitShots();
        } finally {
          flushing = false;
        }
      }
      return last;
    }
  }

  @Override
  public void waitUntilIdle() {
    synchronized (lock) {
      checkOpen();
      if (!repeating.isEmpty()) {
        throw error(INVALID_OPERATION, "Camera 0: Try to waitUntilIdle when there are active streaming requests");
      }
      awaitShots();
    }
  }

  @Override
  public CameraMetadataNative createDefaultRequest(int templateId) {
    synchronized (lock) {
      checkOpen();
    }
    CameraMetadataNative m = CameraFacts.defaultRequest(sensor, templateId);
    if (m == null) {
      throw error(ILLEGAL_ARGUMENT, "Camera 0: Template ID " + templateId + " is invalid or not supported: Invalid argument "
          + "(-22)");
    }
    return m;
  }

  @Override
  public CameraMetadataNative getCameraInfo() {
    return CameraFacts.characteristics(sensor);
  }

  /** The results are given in the callbacks themselves, never by this queue. */
  @Override
  public MQDescriptor getCaptureResultMetadataQueue() {
    MQDescriptor none = new MQDescriptor();
    none.grantors = new GrantorDescriptor[0];
    none.handle = new NativeHandle();
    none.handle.fds = new ParcelFileDescriptor[0];
    none.handle.ints = new int[0];
    return none;
  }

  /** AUDIO_RESTRICTION_*: what the vibrator and the sounds of the system would respect. */
  private int audioRestriction;

  @Override
  public void setCameraAudioRestriction(int mode) {
    synchronized (lock) {
      checkOpen();
      if (mode != 0 && mode != 1 && mode != 3) throw error(ILLEGAL_ARGUMENT, "Camera 0: invalid audio restriction mode " + mode);
      audioRestriction = mode;
    }
  }

  @Override
  public int getGlobalAudioRestriction() {
    synchronized (lock) {
      checkOpen();
      return audioRestriction;
    }
  }

  // --- for the old Camera: streams of the size it wants, whatever the surface is, and requests without CaptureRequest ---

  /** Its size and the way it is shown are those of the next {@link #submit}. */
  int createStream(Surface surface) {
    synchronized (lock) {
      checkOpen();
      int[] info = CameraPictures.nativeDescribe(surface);
      long output = info == null ? 0 : CameraPictures.nativeOutput(surface);
      if (output == 0) throw error(ILLEGAL_ARGUMENT, "Camera 0: Surface is NULL");
      Stream s = new Stream(nextStream, MIRROR_AUTO);
      s.format = CameraFacts.IMPLEMENTATION_DEFINED;
      s.encoder = info[4] != 0;
      s.surfaces.add(surface);
      s.outputs.add(output);
      streams.put(nextStream, s);
      return nextStream++;
    }
  }

  /** While no request has it. */
  void setSize(int streamId, int width, int height) {
    synchronized (lock) {
      checkOpen();
      Stream s = streams.get(streamId);
      s.width = width;
      s.height = height;
    }
  }

  void setShown(int streamId, int transform, int turn, boolean mirror) {
    synchronized (lock) {
      checkOpen();
      streams.get(streamId).shown = new int[] {transform, turn, mirror ? 1 : 0};
    }
  }

  void setInterval(int streamId, long nanos) {
    synchronized (lock) {
      checkOpen();
      streams.get(streamId).interval = nanos;
    }
  }

  /** The number of the request, as its callbacks have it. */
  int submit(CameraMetadataNative settings, int[] streamIds, Taker taker, boolean streaming) {
    synchronized (lock) {
      checkOpen();
      Shot s = new Shot();
      s.settings = settings;
      s.requestId = nextRequest++;
      s.repeating = streaming;
      s.taker = taker;
      for (int id : streamIds) s.targets.add(new Target(streams.get(id), 0));
      if (streaming) {
        repeatingLast = NO_FRAMES;
        repeating = new ArrayList<>(List.of(s));
        streamingRequest = s.requestId;
      } else {
        pending.add(s);
      }
      lock.notifyAll();
      return s.requestId;
    }
  }

  /** No more pictures of the repeating request; the others still have theirs. */
  void pause() {
    synchronized (lock) {
      checkOpen();
      stopRepeating();
    }
  }

  /** ... and none on its way when it returns; not to be called on the camera's thread. */
  void drain() {
    synchronized (lock) {
      checkOpen();
      stopRepeating();
      flushing = true;
      try {
        awaitShots();
      } finally {
        flushing = false;
      }
    }
  }

  // --- the camera's thread ---

  /** waitForNextRequestLocked; with the lock. */
  private Shot next() {
    if (pending.isEmpty() && !repeating.isEmpty()) {
      pending.addAll(repeating);
      repeatingLast = nextFrame + repeating.size() - 1;
    }
    Shot s = pending.poll();
    if (s != null && pending.isEmpty() && !s.repeating) tell(callbacks::onRequestQueueEmpty);
    return s;
  }

  private void loop() {
    try {
      while (true) {
        Shot shot;
        long frame = 0;
        boolean linger = false;
        synchronized (lock) {
          busy = false;
          lock.notifyAll();
          shot = closed ? null : next();
          if (shot == null && !closed) {
            if (!idleTold) {
              idleTold = true;
              tell(callbacks::onDeviceIdle);
            }
            linger = feed != 0;
            lock.wait(linger ? LINGER_MS : 0);
            shot = closed ? null : next();
          }
          if (closed) break;
          if (shot != null) {
            busy = true;
            current = shot;
            idleTold = false;
            frame = nextFrame++;
          }
        }
        if (shot != null) {
          take(shot, frame);
        } else if (linger) {
          closeFeed();
        }
      }
    } catch (InterruptedException e) {  // nobody interrupts it
    } catch (Throwable t) {
      System.err.println("E/Camera3-Device: " + t);
      t.printStackTrace();
      fail(CAMERA_DEVICE);
    } finally {
      end();
    }
  }

  /** The PC's camera first, then the right to it. */
  private void end() {
    closeFeed();
    synchronized (lock) {
      for (Stream s : streams.values()) release(s);
      streams.clear();
      busy = false;
      lock.notifyAll();
    }
    try {
      lease.disconnect();
    } catch (RemoteException | RuntimeException e) {  // the system is gone, or took it back already
    }
  }

  private void closeFeed() {
    long gone;
    synchronized (lock) {
      gone = feed;
      feed = 0;
    }
    if (gone == 0) return;
    CameraPictures.nativeClose(gone);
    lastPicture = 0;
    lastTaken = 0;
    try {
      lease.waitUntilIdle();
    } catch (RemoteException | RuntimeException e) {  // the lease ends with it
    }
  }

  /** False when the camera may not open: the device is lost. */
  private boolean openFeed() {
    if (feed != 0) return true;
    try {
      lease.startStreaming(new int[0], new int[0]);
    } catch (ServiceSpecificException e) {
      fail(e.errorCode == DISCONNECTED ? CAMERA_DISCONNECTED
          : e.errorCode == DISABLED || e.errorCode == PERMISSION_DENIED ? CAMERA_DISABLED : CAMERA_DEVICE);
      return false;
    } catch (RemoteException e) {
      fail(CAMERA_DEVICE);
      return false;
    }
    synchronized (lock) {
      if (closed) return false;
      feed = CameraPictures.nativeOpen();
    }
    return true;
  }

  /** How many degrees counterclockwise the display is turned from the way the device is made; looked at now and then. */
  private int displayRotation() {
    long now = SystemClock.elapsedRealtime();
    if (rotationAt == 0 || now - rotationAt >= ROTATION_MS) {
      rotationAt = now;
      Object displays = Reflect.callStatic(Reflect.type("android.hardware.display.DisplayManagerGlobal"), "getInstance");
      Object info = Reflect.call(displays, "getDisplayInfo", 0);
      rotation = info == null ? 0 : 90 * (Integer) Reflect.get(info, "rotation");
    }
    return rotation;
  }

  /** The sensor's picture turned so many degrees clockwise is upright on the display as it is now. */
  private int uprightTurn() {
    int display = displayRotation();
    return (sensor.front ? sensor.orientation + display : sensor.orientation - display + 360) % 360;
  }

  /** The picture of a request: not older than it, and not sooner than its pace allows. */
  private boolean expose(Shot shot) {
    int[] fps = CameraTags.getInts(shot.settings, "android.control.aeTargetFpsRange", 2);
    int most = fps == null || fps[1] <= 0 ? sensor.fps : Math.min(fps[1], sensor.fps);
    long least = 1_000_000_000L / most - 250_000_000L / sensor.fps;
    int turn = (360 - uprightTurn()) % 360;
    while (true) {
      synchronized (lock) {
        if (closed) return false;
      }
      long got = CameraPictures.nativeNext(feed, lastPicture, 1000, turn, sensor.width, sensor.height);
      if (got > 0) {
        lastPicture = got;
        long when = CameraPictures.nativeTime(feed);
        if (lastTaken != 0 && when - lastTaken < least) continue;
        lastTaken = when;
        return true;
      }
      int status = (int) -got;
      if (status == CameraPictures.WAITING) continue;
      synchronized (lock) {
        if (closed) return false;
      }
      if (status == CameraPictures.ABSENT) {
        try {
          lease.tearDown(0);
        } catch (RemoteException | RuntimeException e) {  // it is told below all the same
        }
      }
      fail(status == CameraPictures.ABSENT ? CAMERA_DISCONNECTED : status == CameraPictures.DENIED ? CAMERA_DISABLED
          : CAMERA_DEVICE);
      return false;
    }
  }

  /** android.scaler.cropRegion within what android.control.zoomRatio leaves, in the pixels of the sensor. */
  private int[] crop(CameraMetadataNative settings, float zoom) {
    int[] r = CameraTags.getInts(settings, "android.scaler.cropRegion", 4);
    double left = 0, top = 0, right = sensor.width, bottom = sensor.height;
    if (r != null && r[2] > 0 && r[3] > 0) {
      // No smaller than the greatest zoom.
      double w = Math.min(sensor.width, Math.max(r[2], sensor.width / CameraFacts.MAX_ZOOM));
      double h = Math.min(sensor.height, Math.max(r[3], sensor.height / CameraFacts.MAX_ZOOM));
      left = Math.max(0, Math.min(r[0], sensor.width - w));
      top = Math.max(0, Math.min(r[1], sensor.height - h));
      right = left + w;
      bottom = top + h;
    }
    double x = sensor.width / 2.0, y = sensor.height / 2.0;
    return new int[] {(int) Math.round(x + (left - x) / zoom), (int) Math.round(y + (top - y) / zoom),
        (int) Math.round(x + (right - x) / zoom), (int) Math.round(y + (bottom - y) / zoom)};
  }

  private static float zoom(CameraMetadataNative settings) {
    float zoom = CameraTags.getFloat(settings, "android.control.zoomRatio", 1);
    return zoom >= 1 ? Math.min(zoom, CameraFacts.MAX_ZOOM) : 1;
  }

  private void take(Shot shot, long frame) {
    if (!openFeed() || !expose(shot)) return;
    long when = lastTaken, completed = lastCompleted;
    tell(() -> callbacks.onCaptureStarted(extras(shot, frame, 0, -1, completed), when));
    float zoom = zoom(shot.settings);
    int[] crop = crop(shot.settings, zoom);
    for (Target t : shot.targets) {
      if (t.stream.interval > 0) {
        if (t.stream.taken != 0 && when - t.stream.taken < t.stream.interval) continue;
        t.stream.taken = when;
      }
      if (give(t, shot, crop, when)) continue;
      synchronized (lock) {
        if (closed) return;
      }
      tell(() -> callbacks.onDeviceError(CAMERA_BUFFER, extras(shot, frame, 0, t.stream.id, completed)));
      abandoned(t);
    }
    if (shot.taker != null) shot.taker.taken(feed, crop, when);
    CameraMetadataNative result = result(shot, frame, when, zoom);
    tell(() -> callbacks.onResultReceived(CameraMetadataInfo.metadata(result), extras(shot, frame, 1, -1, completed),
        new PhysicalCaptureResultInfo[0]));
    lastCompleted = frame;
  }

  /** A surface nobody reads any more ends the repeating request that has it, once. */
  private void abandoned(Target t) {
    if (CameraPictures.nativeDescribe(t.surface) != null) return;
    synchronized (lock) {
      boolean used = false;
      for (Shot shot : repeating) {
        for (Target other : shot.targets) used |= other.stream == t.stream && other.surface == t.surface;
      }
      if (!used) return;
      int request = streamingRequest;
      long last = stopRepeating();
      pending.removeIf(s -> s.repeating);
      tell(() -> callbacks.onRepeatingRequestError(last, request));
    }
  }

  /** False when the surface did not take it. */
  private boolean give(Target t, Shot shot, int[] crop, long when) {
    Stream s = t.stream;
    long output = t.output;
    // As a HAL that has no buffer: until the application gives one back.
    while (!CameraPictures.nativeRoom(output, 50)) {
      synchronized (lock) {
        if (closed || flushing) return false;
      }
    }
    if (s.format == CameraFacts.BLOB) {
      byte[] jpeg = jpeg(feed, shot.settings, crop, s.width, s.height);
      return jpeg != null && CameraPictures.nativeQueueJpeg(output, jpeg, s.width, s.height, when);
    }
    int[] shown = s.shown;
    if (shown != null) {
      return CameraPictures.nativeShow(feed, output, crop, s.width, s.height, shown[0], shown[1], shown[2] != 0);
    }
    // getRotationTransform, for the consumer that turns the pictures itself: flips first, then turns.
    int flip = s.mirror == MIRROR_H || s.mirror == MIRROR_AUTO && sensor.front ? FLIP_H : s.mirror == MIRROR_V ? FLIP_V : 0;
    int quarter = sensor.orientation / 90;
    // An encoder takes the pictures as they are: what is said of their orientation goes with the film.
    int transform = s.encoder ? 0 : flip == 0 ? ROTATIONS[quarter] : flip ^ ROTATIONS[(4 - quarter) % 4];
    int turn = uprightTurn();
    if (flip == FLIP_V) turn = (turn + 180) % 360;  // the other axis: half a turn more
    return CameraPictures.nativeShow(feed, output, crop, s.width, s.height, transform, turn, flip != 0);
  }

  /** The JPEG of the last picture, as the android.jpeg.* settings want it. */
  static byte[] jpeg(long feed, CameraMetadataNative settings, int[] crop, int width, int height) {
    int[] thumbnail = CameraTags.getInts(settings, "android.jpeg.thumbnailSize", 2);
    int[] how = {width, height, quality(settings, "android.jpeg.quality"),
        CameraTags.getInt(settings, "android.jpeg.orientation", 0), thumbnail == null ? 0 : thumbnail[0],
        thumbnail == null ? 0 : thumbnail[1], quality(settings, "android.jpeg.thumbnailQuality")};
    double[] place = CameraTags.getDoubles(settings, "android.jpeg.gpsCoordinates", 3);
    byte[] method = CameraTags.getBytes(settings, "android.jpeg.gpsProcessingMethod");
    int length = 0;
    while (method != null && length < method.length && method[length] != 0) length++;
    java.util.Date now = new java.util.Date();
    return CameraPictures.nativeJpeg(feed, crop, how, place, CameraTags.getLong(settings, "android.jpeg.gpsTimestamp", 0),
        method == null ? null : new String(method, 0, length, java.nio.charset.StandardCharsets.US_ASCII),
        new java.text.SimpleDateFormat("yyyy:MM:dd HH:mm:ss", java.util.Locale.US).format(now), (int) (now.getTime() % 1000),
        CameraTags.getFloat(settings, "android.lens.focalLength", 0), CameraTags.getFloat(settings, "android.lens.aperture", 0));
  }

  private static int quality(CameraMetadataNative settings, String name) {
    return Math.max(1, Math.min(100, CameraTags.getByte(settings, name, 90)));
  }

  /** The settings of the request as they were followed, and what the camera did by itself. */
  private CameraMetadataNative result(Shot shot, long frame, long when, float zoom) {
    CameraMetadataNative m = new CameraMetadataNative(shot.settings);
    CameraMetadataNative own = CameraFacts.defaultRequest(sensor, CameraFacts.PREVIEW);
    for (String name : new String[] {"android.colorCorrection.aberrationMode", "android.control.aeAntibandingMode",
        "android.control.aeExposureCompensation", "android.control.aeLock", "android.control.aeMode", "android.control.afMode",
        "android.control.awbLock", "android.control.awbMode", "android.control.effectMode", "android.control.mode",
        "android.control.sceneMode", "android.control.videoStabilizationMode", "android.edge.mode", "android.flash.mode",
        "android.hotPixel.mode", "android.lens.aperture", "android.lens.focalLength", "android.lens.focusDistance",
        "android.lens.opticalStabilizationMode", "android.noiseReduction.mode", "android.scaler.rotateAndCrop",
        "android.statistics.faceDetectMode", "android.statistics.hotPixelMapMode", "android.statistics.lensShadingMapMode",
        "android.tonemap.mode"}) {
      CameraTags.copy(own, m, name);
    }
    if (CameraTags.getInts(m, "android.scaler.cropRegion", 4) == null) CameraTags.copy(own, m, "android.scaler.cropRegion");
    CameraTags.floats(m, "android.control.zoomRatio", zoom);
    CameraTags.bytes(m, "android.control.aeState", 2 /* CONVERGED */);
    CameraTags.bytes(m, "android.control.afState", 0 /* INACTIVE */);
    CameraTags.bytes(m, "android.control.awbState", 2 /* CONVERGED */);
    CameraTags.bytes(m, "android.flash.state", 0 /* UNAVAILABLE */);
    CameraTags.bytes(m, "android.lens.state", 0 /* STATIONARY */);
    CameraTags.bytes(m, "android.statistics.sceneFlicker", 0);
    CameraTags.bytes(m, "android.request.pipelineDepth", 1);
    CameraTags.ints(m, "android.request.id", shot.requestId);
    CameraTags.longs(m, "android.sensor.timestamp", when);
    CameraTags.longs(m, "android.sensor.rollingShutterSkew", 0);
    CameraTags.longs(m, "android.sync.frameNumber", frame);
    return m;
  }
}
