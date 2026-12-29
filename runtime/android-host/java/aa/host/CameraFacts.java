package aa.host;

import android.hardware.camera2.impl.CameraMetadataNative;
import java.util.ArrayList;
import java.util.List;

/**
 * What the camera is and does, as a HAL says it (hardware/google/camera/devices/EmulatedCamera for the set of the keys,
 * android-17.0.0_r1): the characteristics of a LIMITED camera and the settings its templates ask for. LIMITED and not FULL,
 * since a webcam sets its exposure, its focus and its colours by itself, and says nothing of them; not LEGACY either: each
 * picture has the settings of its own request, and the zoom, the sizes and the fields of the JPEG are really those asked for.
 *
 * <p>What the PC does not know of its webcam (lens, size of the sensor) is that of an ordinary one: 65 degrees wide.
 */
public final class CameraFacts {
  /** HAL_PIXEL_FORMAT_*: what the framework calls JPEG, PRIVATE and YUV_420_888. */
  static final int BLOB = 0x21, IMPLEMENTATION_DEFINED = 0x22, YCBCR_420_888 = 0x23;
  /** CameraDevice.TEMPLATE_*. */
  static final int PREVIEW = 1, STILL_CAPTURE = 2, RECORD = 3, VIDEO_SNAPSHOT = 4, ZERO_SHUTTER_LAG = 5, MANUAL = 6;
  public static final float MAX_ZOOM = 4;
  private static final float SENSOR_WIDTH_MM = 3.6f, FOCAL_LENGTH_MM = 2.83f, APERTURE = 2.0f;
  /** Those of Android's table (CameraProfiles, CTS) that a sensor may have, the largest first. */
  private static final int[][] SIZES = {
      {3840, 2160}, {2560, 1440}, {1920, 1080}, {1600, 1200}, {1440, 1080}, {1280, 960}, {1280, 720}, {1024, 768}, {960, 720},
      {800, 600}, {720, 480}, {640, 480}, {640, 360}, {352, 288}, {320, 240}, {176, 144}};
  private static final int[] THUMBNAILS = {0, 0, 160, 90, 160, 120, 176, 144, 320, 180, 320, 240};

  private static final String[] REQUEST_KEYS = {
      "android.colorCorrection.aberrationMode", "android.control.aeAntibandingMode",
      "android.control.aeExposureCompensation", "android.control.aeLock", "android.control.aeMode",
      "android.control.aePrecaptureTrigger", "android.control.aeTargetFpsRange", "android.control.afMode",
      "android.control.afTrigger", "android.control.awbLock", "android.control.awbMode", "android.control.captureIntent",
      "android.control.effectMode", "android.control.mode", "android.control.sceneMode",
      "android.control.videoStabilizationMode", "android.control.zoomRatio", "android.edge.mode", "android.flash.mode",
      "android.hotPixel.mode", "android.jpeg.gpsCoordinates", "android.jpeg.gpsProcessingMethod", "android.jpeg.gpsTimestamp",
      "android.jpeg.orientation", "android.jpeg.quality", "android.jpeg.thumbnailQuality", "android.jpeg.thumbnailSize",
      "android.lens.aperture", "android.lens.focalLength", "android.lens.focusDistance",
      "android.lens.opticalStabilizationMode", "android.noiseReduction.mode", "android.request.id",
      "android.scaler.cropRegion", "android.scaler.rotateAndCrop", "android.statistics.faceDetectMode",
      "android.statistics.hotPixelMapMode", "android.statistics.lensShadingMapMode", "android.tonemap.mode"};
  private static final String[] RESULT_KEYS = {
      "android.control.aeState", "android.control.afState", "android.control.awbState", "android.flash.state",
      "android.lens.state", "android.request.pipelineDepth", "android.sensor.rollingShutterSkew", "android.sensor.timestamp",
      "android.statistics.sceneFlicker"};

  private CameraFacts() {}

  /** The sizes of the pictures it gives: its own, then the usual ones it holds. */
  public static List<int[]> sizes(HostCamera.Sensor s) {
    List<int[]> out = new ArrayList<>();
    out.add(new int[] {s.width, s.height});
    for (int[] size : SIZES) {
      if (size[0] <= s.width && size[1] <= s.height && (size[0] != s.width || size[1] != s.height)) out.add(size);
    }
    return out;
  }

  /** The largest JPEG: that of noise at the best quality takes less than three bytes a pixel. */
  static int jpegMaxSize(HostCamera.Sensor s) {
    return s.width * s.height * 3 + (256 << 10);
  }

  private static int[] tags(String[]... names) {
    List<Integer> all = new ArrayList<>();
    for (String[] some : names) for (String name : some) all.add(CameraMetadataNative.getTag(name));
    int[] out = new int[all.size()];
    for (int i = 0; i < out.length; i++) out[i] = all.get(i);
    return out;
  }

  private static int[] ranges(HostCamera.Sensor s) {
    int slow = Math.min(15, s.fps);
    return slow == s.fps ? new int[] {s.fps, s.fps} : new int[] {slow, s.fps, s.fps, s.fps};
  }

  public static CameraMetadataNative characteristics(HostCamera.Sensor s) {
    CameraMetadataNative m = new CameraMetadataNative();
    CameraTags.bytes(m, "android.info.supportedHardwareLevel", 0 /* LIMITED */);
    CameraTags.bytes(m, "android.info.version", versionBytes());
    CameraTags.bytes(m, "android.request.availableCapabilities", 0 /* BACKWARD_COMPATIBLE */);
    CameraTags.ints(m, "android.request.maxNumOutputStreams", 0, 3, 1);
    CameraTags.ints(m, "android.request.maxNumInputStreams", 0);
    CameraTags.ints(m, "android.request.partialResultCount", 1);
    CameraTags.bytes(m, "android.request.pipelineMaxDepth", 4);
    CameraTags.ints(m, "android.sync.maxLatency", 0 /* PER_FRAME_CONTROL */);

    // The sensor and its lens.
    CameraTags.bytes(m, "android.lens.facing", s.front ? 0 : 1);
    CameraTags.floats(m, "android.lens.info.availableApertures", APERTURE);
    CameraTags.floats(m, "android.lens.info.availableFilterDensities", 0);
    CameraTags.floats(m, "android.lens.info.availableFocalLengths", FOCAL_LENGTH_MM);
    CameraTags.bytes(m, "android.lens.info.availableOpticalStabilization", 0);
    CameraTags.floats(m, "android.lens.info.hyperfocalDistance", 0);
    CameraTags.floats(m, "android.lens.info.minimumFocusDistance", 0);  // a fixed focus
    CameraTags.bytes(m, "android.lens.info.focusDistanceCalibration", 0);
    CameraTags.ints(m, "android.sensor.orientation", s.orientation);
    CameraTags.ints(m, "android.sensor.info.activeArraySize", 0, 0, s.width, s.height);
    CameraTags.ints(m, "android.sensor.info.preCorrectionActiveArraySize", 0, 0, s.width, s.height);
    CameraTags.ints(m, "android.sensor.info.pixelArraySize", s.width, s.height);
    CameraTags.floats(m, "android.sensor.info.physicalSize", SENSOR_WIDTH_MM, SENSOR_WIDTH_MM * s.height / s.width);
    CameraTags.bytes(m, "android.sensor.info.timestampSource", 0 /* UNKNOWN: System.nanoTime */);
    CameraTags.ints(m, "android.sensor.availableTestPatternModes", 0);

    // What it does by itself, and lets nobody set.
    CameraTags.bytes(m, "android.colorCorrection.availableAberrationModes", 0);
    CameraTags.bytes(m, "android.control.aeAvailableAntibandingModes", 3 /* AUTO */);
    CameraTags.bytes(m, "android.control.aeAvailableModes", 1 /* ON */);
    CameraTags.ints(m, "android.control.aeAvailableTargetFpsRanges", ranges(s));
    CameraTags.ints(m, "android.control.aeCompensationRange", 0, 0);
    CameraTags.ints(m, "android.control.aeCompensationStep", 0, 1);
    CameraTags.bytes(m, "android.control.aeLockAvailable", 0);
    CameraTags.bytes(m, "android.control.afAvailableModes", 0 /* OFF */);
    CameraTags.bytes(m, "android.control.availableEffects", 0);
    CameraTags.bytes(m, "android.control.availableModes", 1 /* AUTO */);
    CameraTags.bytes(m, "android.control.availableSceneModes", 0);
    CameraTags.bytes(m, "android.control.availableVideoStabilizationModes", 0);
    CameraTags.bytes(m, "android.control.awbAvailableModes", 1 /* AUTO */);
    CameraTags.bytes(m, "android.control.awbLockAvailable", 0);
    CameraTags.ints(m, "android.control.maxRegions", 0, 0, 0);
    CameraTags.floats(m, "android.control.zoomRatioRange", 1, MAX_ZOOM);
    CameraTags.bytes(m, "android.edge.availableEdgeModes", 0);
    CameraTags.bytes(m, "android.flash.info.available", 0);
    CameraTags.bytes(m, "android.hotPixel.availableHotPixelModes", 0);
    CameraTags.bytes(m, "android.noiseReduction.availableNoiseReductionModes", 0);
    CameraTags.bytes(m, "android.statistics.info.availableFaceDetectModes", 0);
    CameraTags.bytes(m, "android.statistics.info.availableHotPixelMapModes", 0);
    CameraTags.bytes(m, "android.statistics.info.availableLensShadingMapModes", 0);
    CameraTags.ints(m, "android.statistics.info.maxFaceCount", 0);
    CameraTags.bytes(m, "android.tonemap.availableToneMapModes", 1 /* FAST */);
    CameraTags.ints(m, "android.tonemap.maxCurvePoints", 0);

    // The pictures.
    CameraTags.floats(m, "android.scaler.availableMaxDigitalZoom", MAX_ZOOM);
    CameraTags.bytes(m, "android.scaler.croppingType", 1 /* FREEFORM */);
    CameraTags.bytes(m, "android.scaler.availableRotateAndCropModes", 0);
    CameraTags.ints(m, "android.jpeg.availableThumbnailSizes", THUMBNAILS);
    CameraTags.ints(m, "android.jpeg.maxSize", jpegMaxSize(s));
    List<int[]> sizes = sizes(s);
    int[] formats = {IMPLEMENTATION_DEFINED, YCBCR_420_888, BLOB};
    int[] streams = new int[formats.length * sizes.size() * 4];
    long[] durations = new long[streams.length], stalls = new long[streams.length];
    long frame = 1_000_000_000L / s.fps;
    int at = 0;
    for (int format : formats) {
      for (int[] size : sizes) {
        streams[at] = format;
        streams[at + 1] = size[0];
        streams[at + 2] = size[1];
        streams[at + 3] = 0;  // OUTPUT
        durations[at] = stalls[at] = format;
        durations[at + 1] = stalls[at + 1] = size[0];
        durations[at + 2] = stalls[at + 2] = size[1];
        durations[at + 3] = frame;
        stalls[at + 3] = format == BLOB ? frame : 0;
        at += 4;
      }
    }
    CameraTags.ints(m, "android.scaler.availableStreamConfigurations", streams);
    CameraTags.longs(m, "android.scaler.availableMinFrameDurations", durations);
    CameraTags.longs(m, "android.scaler.availableStallDurations", stalls);

    CameraTags.ints(m, "android.request.availableRequestKeys", tags(REQUEST_KEYS));
    CameraTags.ints(m, "android.request.availableResultKeys", tags(REQUEST_KEYS, RESULT_KEYS));
    CameraTags.ints(m, "android.request.availableSessionKeys");
    CameraTags.ints(m, "android.request.availableCharacteristicsKeys", characteristicsKeys(m));
    return m;
  }

  private static int[] versionBytes() {
    byte[] name = "AnyAndroid".getBytes(java.nio.charset.StandardCharsets.US_ASCII);
    int[] out = new int[name.length + 1];
    for (int i = 0; i < name.length; i++) out[i] = name[i];
    return out;
  }

  /** Every tag this class gives, but android.jpeg.maxSize and the like, which CameraCharacteristics does not know. */
  private static int[] characteristicsKeys(CameraMetadataNative m) {
    String[] names = {
        "android.colorCorrection.availableAberrationModes", "android.control.aeAvailableAntibandingModes",
        "android.control.aeAvailableModes", "android.control.aeAvailableTargetFpsRanges", "android.control.aeCompensationRange",
        "android.control.aeCompensationStep", "android.control.aeLockAvailable", "android.control.afAvailableModes",
        "android.control.availableEffects", "android.control.availableModes", "android.control.availableSceneModes",
        "android.control.availableVideoStabilizationModes", "android.control.awbAvailableModes",
        "android.control.awbLockAvailable", "android.control.maxRegions", "android.control.zoomRatioRange",
        "android.edge.availableEdgeModes", "android.flash.info.available", "android.hotPixel.availableHotPixelModes",
        "android.info.supportedHardwareLevel", "android.info.version", "android.jpeg.availableThumbnailSizes",
        "android.lens.facing", "android.lens.info.availableApertures", "android.lens.info.availableFilterDensities",
        "android.lens.info.availableFocalLengths", "android.lens.info.availableOpticalStabilization",
        "android.lens.info.focusDistanceCalibration", "android.lens.info.hyperfocalDistance",
        "android.lens.info.minimumFocusDistance", "android.noiseReduction.availableNoiseReductionModes",
        "android.request.availableCapabilities", "android.request.maxNumInputStreams", "android.request.maxNumOutputStreams",
        "android.request.partialResultCount", "android.request.pipelineMaxDepth", "android.scaler.availableMaxDigitalZoom",
        "android.scaler.availableMinFrameDurations", "android.scaler.availableRotateAndCropModes",
        "android.scaler.availableStallDurations", "android.scaler.availableStreamConfigurations",
        "android.scaler.croppingType", "android.sensor.availableTestPatternModes", "android.sensor.info.activeArraySize",
        "android.sensor.info.physicalSize", "android.sensor.info.pixelArraySize",
        "android.sensor.info.preCorrectionActiveArraySize", "android.sensor.info.timestampSource",
        "android.sensor.orientation", "android.statistics.info.availableFaceDetectModes",
        "android.statistics.info.availableHotPixelMapModes", "android.statistics.info.availableLensShadingMapModes",
        "android.statistics.info.maxFaceCount", "android.sync.maxLatency", "android.tonemap.availableToneMapModes",
        "android.tonemap.maxCurvePoints"};
    for (String name : names) {
      if (m.readValues(CameraMetadataNative.getTag(name)) == null) throw new IllegalStateException(name);
    }
    return tags(names);
  }

  /** ICameraDevice::constructDefaultRequestSettings; null for a template that needs what it cannot do. */
  public static CameraMetadataNative defaultRequest(HostCamera.Sensor s, int template) {
    if (template < PREVIEW || template > VIDEO_SNAPSHOT) return null;
    CameraMetadataNative m = new CameraMetadataNative();
    CameraTags.bytes(m, "android.colorCorrection.aberrationMode", 0);
    CameraTags.bytes(m, "android.control.aeAntibandingMode", 3);
    CameraTags.ints(m, "android.control.aeExposureCompensation", 0);
    CameraTags.bytes(m, "android.control.aeLock", 0);
    CameraTags.bytes(m, "android.control.aeMode", 1);
    CameraTags.bytes(m, "android.control.aePrecaptureTrigger", 0);
    // A film has a steady pace.
    boolean film = template == RECORD || template == VIDEO_SNAPSHOT;
    CameraTags.ints(m, "android.control.aeTargetFpsRange", film ? s.fps : Math.min(15, s.fps), s.fps);
    CameraTags.bytes(m, "android.control.afMode", 0);
    CameraTags.bytes(m, "android.control.afTrigger", 0);
    CameraTags.bytes(m, "android.control.awbLock", 0);
    CameraTags.bytes(m, "android.control.awbMode", 1);
    CameraTags.bytes(m, "android.control.captureIntent", template);
    CameraTags.bytes(m, "android.control.effectMode", 0);
    CameraTags.bytes(m, "android.control.mode", 1);
    CameraTags.bytes(m, "android.control.sceneMode", 0);
    CameraTags.bytes(m, "android.control.videoStabilizationMode", 0);
    CameraTags.floats(m, "android.control.zoomRatio", 1);
    CameraTags.bytes(m, "android.edge.mode", 0);
    CameraTags.bytes(m, "android.flash.mode", 0);
    CameraTags.bytes(m, "android.hotPixel.mode", 0);
    CameraTags.ints(m, "android.jpeg.orientation", 0);
    CameraTags.bytes(m, "android.jpeg.quality", 95);
    CameraTags.bytes(m, "android.jpeg.thumbnailQuality", 85);
    boolean wide = s.width * 3 > s.height * 4;
    CameraTags.ints(m, "android.jpeg.thumbnailSize", 320, wide ? 180 : 240);
    CameraTags.floats(m, "android.lens.aperture", APERTURE);
    CameraTags.floats(m, "android.lens.focalLength", FOCAL_LENGTH_MM);
    CameraTags.floats(m, "android.lens.focusDistance", 0);
    CameraTags.bytes(m, "android.lens.opticalStabilizationMode", 0);
    CameraTags.bytes(m, "android.noiseReduction.mode", 0);
    CameraTags.ints(m, "android.scaler.cropRegion", 0, 0, s.width, s.height);
    CameraTags.bytes(m, "android.scaler.rotateAndCrop", 0);
    CameraTags.bytes(m, "android.statistics.faceDetectMode", 0);
    CameraTags.bytes(m, "android.statistics.hotPixelMapMode", 0);
    CameraTags.bytes(m, "android.statistics.lensShadingMapMode", 0);
    CameraTags.bytes(m, "android.tonemap.mode", 1);
    return m;
  }
}
