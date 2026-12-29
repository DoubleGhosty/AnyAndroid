package aa.host;

import android.hardware.camera2.impl.CameraMetadataNative;
import java.util.ArrayList;
import java.util.LinkedHashMap;
import java.util.List;
import java.util.Map;

/**
 * Camera.Parameters on the service's side: api2/Parameters.cpp (libcameraservice, android-17.0.0_r1) for the camera of
 * {@link CameraFacts}, which has neither lamp, nor focus, nor effects. The keys the application may not change are kept as it
 * gives them, as there; what is refused, setParameters refuses whole.
 */
public final class LegacyParameters {
  private static final int INITIAL_WIDTH = 1920, INITIAL_HEIGHT = 1080, PREVIEW_HEIGHT = 1088, ZOOM_STEPS = 100;
  /** One area of no size and no weight: the whole picture, chosen by the camera. */
  private static final String NO_AREA = "(0,0,0,0,0)";
  /** What these may only be, on a camera that lets nobody choose. */
  private static final String[][] FIXED = {
      {"effect", "none"}, {"antibanding", "auto"}, {"whitebalance", "auto"}, {"focus-mode", "fixed"}, {"scene-mode", "auto"},
      {"flash-mode", "off"}};

  private final HostCamera.Sensor sensor;
  private final List<int[]> previews = new ArrayList<>(), pictures;
  private final int[] ranges;
  /** In the order they were set: between the two ways to say the pace, the last one counts. */
  private Map<String, String> values = new LinkedHashMap<>();
  int[] preview, video, picture;
  private int[] thumbnail, fps;
  boolean yv12;

  public LegacyParameters(HostCamera.Sensor sensor) {
    this.sensor = sensor;
    pictures = CameraFacts.sizes(sensor);
    int[] first = null;
    for (int[] size : pictures) {
      if (size[0] > INITIAL_WIDTH || size[1] > PREVIEW_HEIGHT) continue;
      previews.add(size);
      if (size[1] <= INITIAL_HEIGHT && (first == null || size[0] >= first[0] && size[1] >= first[1])) first = size;
    }
    CameraMetadataNative facts = CameraFacts.characteristics(sensor);
    ranges = CameraTags.getInts(facts, "android.control.aeAvailableTargetFpsRanges");
    int[] thumbnails = CameraTags.getInts(facts, "android.jpeg.availableThumbnailSizes");
    preview = video = first;
    picture = pictures.get(0);
    fps = new int[] {ranges[0], ranges[1]};
    thumbnail = new int[] {0, 0};
    float shape = (float) picture[0] / picture[1];
    for (int i = 0; i < thumbnails.length; i += 2) {
      // getMaxSizeForRatio.
      if (thumbnails[i + 1] > 0 && Math.abs(shape - (float) thumbnails[i] / thumbnails[i + 1]) < 0.01f
          && thumbnails[i] * thumbnails[i + 1] >= thumbnail[0] * thumbnail[1]) {
        thumbnail = new int[] {thumbnails[i], thumbnails[i + 1]};
      }
    }

    put("preview-size", text(preview));
    put("video-size", text(video));
    put("preferred-preview-size-for-video", text(preview));
    put("preview-size-values", text(previews));
    put("video-size-values", text(pictures));
    put("preview-format", "yuv420sp");
    put("preview-format-values", "yuv420p,yuv420sp");
    put("preview-frame-rate", fps[1]);
    put("preview-fps-range", fps[0] * 1000 + "," + fps[1] * 1000);
    StringBuilder all = new StringBuilder();
    for (int i = 0; i < ranges.length; i += 2) {
      all.append(i == 0 ? "" : ",").append('(').append(ranges[i] * 1000).append(',').append(ranges[i + 1] * 1000).append(')');
    }
    put("preview-fps-range-values", all);
    put("preview-frame-rate-values", sensor.fps);
    put("picture-size", text(picture));
    put("picture-size-values", text(pictures));
    put("picture-format", "jpeg");
    put("picture-format-values", "jpeg");
    put("jpeg-thumbnail-width", thumbnail[0]);
    put("jpeg-thumbnail-height", thumbnail[1]);
    List<int[]> small = new ArrayList<>();
    for (int i = 0; i < thumbnails.length; i += 2) small.add(new int[] {thumbnails[i], thumbnails[i + 1]});
    put("jpeg-thumbnail-size-values", text(small));
    put("jpeg-thumbnail-quality", 90);
    put("jpeg-quality", 90);
    put("rotation", 0);
    put("whitebalance", "auto");
    put("whitebalance-values", "auto");
    put("effect", "none");
    put("effect-values", "none");
    put("antibanding", "auto");
    put("antibanding-values", "auto");
    put("focus-mode", "fixed");
    put("focus-mode-values", "fixed");
    put("max-num-focus-areas", 0);
    put("focus-areas", NO_AREA);
    put("focal-length", CameraTags.getFloat(facts, "android.lens.info.availableFocalLengths", 0));
    putAngles();
    put("exposure-compensation", 0);
    put("max-exposure-compensation", 0);
    put("min-exposure-compensation", 0);
    put("exposure-compensation-step", 0f);
    put("auto-exposure-lock-supported", false);
    put("auto-whitebalance-lock-supported", false);
    put("max-num-metering-areas", 0);
    put("metering-areas", NO_AREA);
    put("zoom", 0);
    StringBuilder ratios = new StringBuilder();
    for (int i = 0; i < ZOOM_STEPS; i++) ratios.append(i == 0 ? "" : ",").append((int) (ratio(i) * 100));
    put("zoom-ratios", ratios);
    put("zoom-supported", true);
    put("max-zoom", ZOOM_STEPS - 1);
    put("smooth-zoom-supported", false);
    put("focus-distances", "Infinity,Infinity,Infinity");
    put("max-num-detected-faces-hw", 0);
    put("max-num-detected-faces-sw", 0);
    put("video-frame-format", "android-opaque");
    put("recording-hint", false);
    put("video-snapshot-supported", true);
    put("video-stabilization", false);
    put("video-stabilization-supported", false);
  }

  private static float ratio(int zoom) {
    return 1 + zoom * (CameraFacts.MAX_ZOOM - 1) / (ZOOM_STEPS - 1);
  }

  private static String text(int[] size) {
    return size[0] + "x" + size[1];
  }

  private static String text(List<int[]> sizes) {
    StringBuilder s = new StringBuilder();
    for (int[] size : sizes) s.append(s.length() == 0 ? "" : ",").append(text(size));
    return s.toString();
  }

  /** The last one set comes last. */
  private void put(String key, Object value) {
    values.remove(key);
    values.put(key, String.valueOf(value));
  }

  /** calculatePictureFovs. */
  private void putAngles() {
    CameraMetadataNative facts = CameraFacts.characteristics(sensor);
    float wide = CameraTags.getFloat(facts, "android.sensor.info.physicalSize", 0), high = wide * sensor.height / sensor.width;
    float focal = CameraTags.getFloat(facts, "android.lens.info.availableFocalLengths", 0);
    float array = (float) sensor.width / sensor.height, still = (float) picture[0] / picture[1];
    float across = array > still ? still / array : 1, down = array < still ? array / still : 1;
    put("horizontal-view-angle", (float) Math.toDegrees(2 * Math.atan(across * wide / (2 * focal))));
    put("vertical-view-angle", (float) Math.toDegrees(2 * Math.atan(down * high / (2 * focal))));
  }

  public String flatten() {
    StringBuilder s = new StringBuilder();
    for (Map.Entry<String, String> e : values.entrySet()) {
      s.append(s.length() == 0 ? "" : ";").append(e.getKey()).append('=').append(e.getValue());
    }
    return s.toString();
  }

  /** "640x480", or null. */
  private static int[] size(String s) {
    int x = s == null ? -1 : s.indexOf('x');
    if (x < 0) return null;
    try {
      return new int[] {Integer.parseInt(s.substring(0, x)), Integer.parseInt(s.substring(x + 1))};
    } catch (NumberFormatException e) {
      return null;
    }
  }

  private static boolean has(List<int[]> sizes, int[] wanted) {
    if (wanted == null) return false;
    for (int[] size : sizes) if (size[0] == wanted[0] && size[1] == wanted[1]) return true;
    return false;
  }

  /** CameraParameters::getInt: -1 for what is not there. */
  private static int number(Map<String, String> m, String key) {
    try {
      return Integer.parseInt(m.getOrDefault(key, "-1").trim());
    } catch (NumberFormatException e) {
      return -1;
    }
  }

  private static boolean refused(String key, Map<String, String> m) {
    System.err.println("E/Camera2-Parameters: " + key + " \"" + m.get(key) + "\" is not supported");
    return false;
  }

  /** Parameters::set; false, and nothing changes, when one of them cannot be. `active`: from the preview on; `recording`. */
  public boolean set(String flat, boolean active, boolean recording) {
    Map<String, String> m = new LinkedHashMap<>();
    for (String pair : flat.split(";")) {
      int at = pair.indexOf('=');
      if (at <= 0) continue;
      m.remove(pair.substring(0, at));
      m.put(pair.substring(0, at), pair.substring(at + 1));
    }

    int[] newPreview = size(m.get("preview-size"));
    boolean samePreview = newPreview != null && newPreview[0] == preview[0] && newPreview[1] == preview[1];
    if (!samePreview && (active || !has(previews, newPreview))) return refused("preview-size", m);

    int[] newFps = pace(m);
    if (newFps == null) return false;

    String format = m.get("preview-format");
    boolean newYv12 = "yuv420p".equals(format);
    if (!newYv12 && !"yuv420sp".equals(format) || active && newYv12 != yv12) return refused("preview-format", m);

    int[] newPicture = size(m.get("picture-size"));
    if (!has(pictures, newPicture)) return refused("picture-size", m);
    int[] newThumbnail = {number(m, "jpeg-thumbnail-width"), number(m, "jpeg-thumbnail-height")};
    boolean known = false;
    int[] thumbnails = CameraTags.getInts(CameraFacts.characteristics(sensor), "android.jpeg.availableThumbnailSizes");
    for (int i = 0; i < thumbnails.length; i += 2) {
      known |= thumbnails[i] == newThumbnail[0] && thumbnails[i + 1] == newThumbnail[1];
    }
    if (!known) return refused("jpeg-thumbnail-width", m);
    for (String key : new String[] {"jpeg-thumbnail-quality", "jpeg-quality"}) {
      if (number(m, key) < 0 || number(m, key) > 100) return refused(key, m);
    }
    int rotation = number(m, "rotation");
    if (rotation < 0 || rotation > 270 || rotation % 90 != 0) return refused("rotation", m);
    if (m.containsKey("gps-latitude")) {
      try {
        for (String key : new String[] {"gps-latitude", "gps-longitude", "gps-altitude"}) Double.parseDouble(m.get(key));
        Long.parseLong(m.get("gps-timestamp"));
      } catch (NullPointerException | NumberFormatException e) {
        return refused("gps-latitude", m);
      }
      if (!m.containsKey("gps-processing-method")) return refused("gps-processing-method", m);
    }
    for (String[] fixed : FIXED) {
      if (m.containsKey(fixed[0]) && !m.get(fixed[0]).equals(fixed[1])) return refused(fixed[0], m);
    }
    for (String key : new String[] {"focus-areas", "metering-areas"}) {
      if (m.containsKey(key) && !m.get(key).equals(NO_AREA)) return refused(key, m);
    }
    if (m.containsKey("exposure-compensation") && number(m, "exposure-compensation") != 0) {
      return refused("exposure-compensation", m);
    }
    for (String key : new String[] {"auto-exposure-lock", "auto-whitebalance-lock"}) {
      if (m.containsKey(key)) return refused(key, m);
    }
    if (number(m, "zoom") < 0 || number(m, "zoom") >= ZOOM_STEPS) return refused("zoom", m);
    int[] newVideo = size(m.get("video-size"));
    if (recording) {
      newVideo = video;
    } else if (!has(pictures, newVideo)) {
      return refused("video-size", m);
    }

    values = m;
    preview = newPreview;
    video = newVideo;
    put("video-size", text(video));
    picture = newPicture;
    thumbnail = newThumbnail;
    yv12 = newYv12;
    fps = newFps;
    putAngles();
    return true;
  }

  /** The range of paces: "preview-fps-range", or "preview-frame-rate" when it was set after it. Both then say the same. */
  private int[] pace(Map<String, String> m) {
    String range = m.get("preview-fps-range");
    boolean single = range == null;
    if (m.containsKey("preview-frame-rate") && !single) {
      for (String key : m.keySet()) {
        if (key.equals("preview-fps-range")) single = true;
        if (key.equals("preview-frame-rate")) single = false;
      }
    }
    int[] found = null;
    int wanted = number(m, "preview-frame-rate");
    for (int i = 0; i < ranges.length; i += 2) {
      int[] r = {ranges[i], ranges[i + 1]};
      if (!single) {
        if ((r[0] * 1000 + "," + r[1] * 1000).equals(range)) found = r;
      } else if (r[0] <= wanted && wanted <= r[1]) {
        // A film wants a steady pace, a preview a bright picture.
        boolean better = found == null
            || ("true".equals(m.get("recording-hint")) ? r[0] > found[0] : r[0] < found[0]) || r[0] == found[0] && r[1] < found[1];
        if (better) found = r;
      }
    }
    if (found == null) {
      refused(single ? "preview-frame-rate" : "preview-fps-range", m);
      return null;
    }
    String both = found[0] * 1000 + "," + found[1] * 1000;
    m.remove("preview-frame-rate");
    m.remove("preview-fps-range");
    if (single) {
      m.put("preview-fps-range", both);
      m.put("preview-frame-rate", String.valueOf(wanted));
    } else {
      m.put("preview-frame-rate", String.valueOf(found[1]));
      m.put("preview-fps-range", both);
    }
    return found;
  }

  boolean recordingHint() {
    return "true".equals(values.get("recording-hint"));
  }

  /** What CameraSource changes for a film: its size, and its pace when there is one; false when the camera has not those. */
  boolean setVideo(int width, int height, int frameRate, boolean active, boolean recording) {
    Map<String, String> before = new LinkedHashMap<>(values);
    put("video-size", width + "x" + height);
    if (frameRate > 0) put("preview-frame-rate", frameRate);
    String wanted = flatten();
    values = before;
    if (frameRate > 0 && frameRate != sensor.fps) {
      System.err.println("E/CameraSource: Requested frame rate (" + frameRate + ") is not supported: " + sensor.fps);
      return false;
    }
    return set(wanted, active, recording);
  }

  /** updateRequest: what a request of this template asks for. */
  CameraMetadataNative settings(int template) {
    CameraMetadataNative m = CameraFacts.defaultRequest(sensor, template);
    CameraTags.ints(m, "android.control.aeTargetFpsRange", fps[0], fps[1]);
    CameraTags.floats(m, "android.control.zoomRatio", ratio(number(values, "zoom")));
    CameraTags.ints(m, "android.jpeg.orientation", number(values, "rotation"));
    CameraTags.bytes(m, "android.jpeg.quality", number(values, "jpeg-quality"));
    CameraTags.bytes(m, "android.jpeg.thumbnailQuality", number(values, "jpeg-thumbnail-quality"));
    CameraTags.ints(m, "android.jpeg.thumbnailSize", thumbnail[0], thumbnail[1]);
    if (values.containsKey("gps-latitude")) {
      CameraTags.doubles(m, "android.jpeg.gpsCoordinates", Double.parseDouble(values.get("gps-latitude")),
          Double.parseDouble(values.get("gps-longitude")), Double.parseDouble(values.get("gps-altitude")));
      CameraTags.longs(m, "android.jpeg.gpsTimestamp", Long.parseLong(values.get("gps-timestamp")));
      byte[] method = values.get("gps-processing-method").getBytes(java.nio.charset.StandardCharsets.US_ASCII);
      int[] bytes = new int[Math.min(method.length, 32) + 1];
      for (int i = 0; i + 1 < bytes.length; i++) bytes[i] = method[i];
      CameraTags.bytes(m, "android.jpeg.gpsProcessingMethod", bytes);
    }
    return m;
  }
}
