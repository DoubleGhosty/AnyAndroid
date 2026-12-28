package aa.host;

import android.app.Activity;
import android.content.Context;
import android.graphics.Bitmap;
import android.media.Image;
import android.media.MediaCodec;
import android.media.MediaCodecInfo;
import android.media.MediaCodecList;
import android.media.MediaExtractor;
import android.media.MediaFormat;
import android.media.MediaMetadataRetriever;
import android.os.Handler;
import android.os.HandlerThread;
import android.os.Looper;
import android.view.SurfaceHolder;
import android.view.SurfaceView;
import android.view.View;
import android.widget.LinearLayout;
import java.io.ByteArrayOutputStream;
import java.nio.ByteBuffer;
import java.util.ArrayList;
import java.util.Arrays;
import java.util.List;
import java.util.concurrent.CountDownLatch;
import java.util.concurrent.TimeUnit;

/**
 * Self-test of the VP8, VP9, AV1, HEVC, MPEG-4 and H.263 decoders (e2e host-media-video): from MediaExtractor's tracks,
 * the buffers and the Images of MediaCodec, a flush in the middle and the asynchronous mode. The clips
 * of 81x61 (82x62 for HEVC) have an odd number of chroma columns. The CRC-32 are
 * those of tests/unit/test_media_video.cpp, which says how the clips were made.
 *
 * As a probe of an application's process (e2e process-video-codecs): MediaMetadataRetriever, then
 * one clip of each format on six SurfaceViews at once, each by an asynchronous MediaCodec; the last pictures stay.
 */
public final class VideoCodecsProbe extends MediaCodec.Callback implements SurfaceHolder.Callback, MediaCodec.OnFrameRenderedListener {
  static final String[] CLIPS = {"testsrc2-vp8.webm", "testsrc2-vp9.mp4", "testsrc2-av1.mp4", "testsrc2-hevc-b.mp4", "testsrc2-mpeg4.mp4",
      "testsrc2-h263.3gp"};
  static final String[] OTHERS = {"testsrc2-vp9-10.mp4", "testsrc2-av1-10.mp4", "testsrc2-av1-gray.mp4", "testsrc2-av1-422.mp4",
      "testsrc2-av1-444.mp4", "testsrc2-av1-444-10.mp4"};
  static final String[] QUADRANTS = {"quadrants-vp8.webm", "quadrants-vp9.webm", "quadrants-av1.mp4", "quadrants-hevc.mp4",
      "quadrants-mpeg4.mp4", "quadrants-h263.3gp"};
  private static final int END = 4;  // MediaCodec.BUFFER_FLAG_END_OF_STREAM
  private static final int SEMI_PLANAR = 21;

  /** The pictures' track, selected; its format in `format`. */
  static MediaExtractor open(String file, MediaFormat[] format) throws Exception {
    MediaExtractor x = MediaExtractorProbe.open(Mp3Probe.DIRECTORY + file);
    for (int i = 0; i < x.getTrackCount(); i++) {
      MediaFormat f = x.getTrackFormat(i);
      if (!f.getString("mime").startsWith("video/")) continue;
      x.selectTrack(i);
      format[0] = f;
      return x;
    }
    throw new IllegalStateException("pas d'images dans " + file);
  }

  /** The next access unit into an input buffer, or the end; whether there are more. */
  static boolean feed(MediaExtractor x, MediaCodec codec, int index) {
    int n = x.readSampleData(codec.getInputBuffer(index), 0);
    codec.queueInputBuffer(index, 0, Math.max(n, 0), n < 0 ? 0 : x.getSampleTime(), n < 0 ? END : 0);
    if (n >= 0) x.advance();
    return n >= 0;
  }

  static String colors(MediaFormat f) {
    StringBuilder b = new StringBuilder();
    for (String key : new String[] {"color-standard", "color-range", "color-transfer"}) {
      b.append(b.length() == 0 ? "" : " ").append(f.containsKey(key) ? String.valueOf(f.getInteger(key)) : "-");
    }
    return b.toString();
  }

  static final class Pictures {
    final List<String> formats = new ArrayList<>();
    final List<byte[]> buffers = new ArrayList<>();
    final List<byte[]> images = new ArrayList<>();
    final StringBuilder times = new StringBuilder();
    boolean ordered = true;
    int width, height;
    private long last = Long.MIN_VALUE;

    void take(MediaCodec codec, int index, MediaCodec.BufferInfo info, boolean image) {
      if (info.size > 0) {
        byte[] data = new byte[info.size];
        ByteBuffer b = codec.getOutputBuffer(index);
        b.get(data);
        buffers.add(data);
        if (image) {
          Image picture = codec.getOutputImage(index);
          images.add(MediaCodecProbe.i420(picture));
          picture.close();
        }
        ordered &= info.presentationTimeUs > last;
        last = info.presentationTimeUs;
        times.append(times.length() == 0 ? "" : " ").append(info.presentationTimeUs / 1000);
      }
      codec.releaseOutputBuffer(index, false);
    }

    void format(MediaFormat f) {
      width = f.getInteger("width");
      height = f.getInteger("height");
      formats.add(MediaCodecProbe.describe(f) + " couleurs " + colors(f));
    }

    static String crcs(List<byte[]> pictures) {
      List<String> s = new ArrayList<>();
      for (byte[] p : pictures) s.add(MediaCodecProbe.crc(p));
      return String.join(" ", s);
    }
  }

  /** Synchronous decoding to the end, after `flushed` access units given for nothing and a flush. */
  static Pictures decode(String file, int colorFormat, boolean images, int flushed, int[] colors) throws Exception {
    MediaFormat[] format = new MediaFormat[1];
    MediaExtractor x = open(file, format);
    if (colorFormat != 0) format[0].setInteger("color-format", colorFormat);
    if (colors != null) {
      format[0].setInteger("color-standard", colors[0]);
      format[0].setInteger("color-range", colors[1]);
      format[0].setInteger("color-transfer", colors[2]);
    }
    MediaCodec codec = MediaCodec.createDecoderByType(format[0].getString("mime"));
    Pictures out = new Pictures();
    try {
      codec.configure(format[0], null, null, 0);
      codec.start();
      // Nothing is taken out of the codec: its change of format is still to come when the flush does.
      for (int i = 0; i < flushed; i++) feed(x, codec, codec.dequeueInputBuffer(5_000_000));
      if (flushed > 0) {
        codec.flush();
        x.seekTo(0, 0);
      }
      MediaCodec.BufferInfo info = new MediaCodec.BufferInfo();
      boolean more = true;
      do {
        if (more) {
          int in = codec.dequeueInputBuffer(0);
          if (in >= 0) more = feed(x, codec, in);
        }
        info.flags = 0;
        int index = codec.dequeueOutputBuffer(info, 10_000);
        if (index == MediaCodecProbe.OUTPUT_FORMAT_CHANGED) out.format(codec.getOutputFormat());
        else if (index >= 0) out.take(codec, index, info, images);
      } while ((info.flags & END) == 0);
      codec.stop();
    } finally {
      codec.release();
      x.release();
    }
    return out;
  }

  static Pictures decodeAsync(String file) throws Exception {
    MediaFormat[] format = new MediaFormat[1];
    MediaExtractor x = open(file, format);
    MediaCodec codec = MediaCodec.createDecoderByType(format[0].getString("mime"));
    Pictures out = new Pictures();
    CountDownLatch done = new CountDownLatch(1);
    HandlerThread thread = new HandlerThread("codec-callbacks");
    thread.start();
    codec.setCallback(new MediaCodec.Callback() {
      private boolean more = true;

      @Override
      public void onInputBufferAvailable(MediaCodec c, int index) {
        if (more) more = feed(x, c, index);
      }

      @Override
      public void onOutputBufferAvailable(MediaCodec c, int index, MediaCodec.BufferInfo info) {
        out.take(c, index, info, false);
        if ((info.flags & END) != 0) done.countDown();
      }

      @Override
      public void onError(MediaCodec c, MediaCodec.CodecException e) {
        out.formats.add("erreur " + e.getMessage());
        done.countDown();
      }

      @Override
      public void onOutputFormatChanged(MediaCodec c, MediaFormat f) {
        out.format(f);
      }
    }, new Handler(thread.getLooper()));
    try {
      codec.configure(format[0], null, null, 0);
      codec.start();
      if (!done.await(30, TimeUnit.SECONDS)) out.formats.add("délai dépassé");
      codec.stop();
    } finally {
      codec.release();
      thread.quitSafely();
      x.release();
    }
    return out;
  }

  /** I420 pictures as their Image shows them: MediaImage leaves out the last chroma column and row of an odd size. */
  private static List<byte[]> shown(Pictures p) {
    List<byte[]> out = new ArrayList<>();
    for (byte[] in : p.buffers) {
      ByteArrayOutputStream kept = new ByteArrayOutputStream();
      kept.write(in, 0, p.width * p.height);
      int stride = (p.width + 1) / 2, rows = (p.height + 1) / 2;
      for (int plane = 0; plane < 2; plane++) {
        for (int y = 0; y < p.height / 2; y++) kept.write(in, p.width * p.height + (plane * rows + y) * stride, p.width / 2);
      }
      out.add(kept.toByteArray());
    }
    return out;
  }

  private static boolean same(List<byte[]> a, List<byte[]> b) {
    boolean same = a.size() == b.size() && !a.isEmpty();
    for (int i = 0; same && i < a.size(); i++) same = Arrays.equals(a.get(i), b.get(i));
    return same;
  }

  /** The colours of the four quarters, each component to the nearest quarter of the scale. */
  private static String corners(Bitmap b) {
    if (b == null) return "aucune";
    StringBuilder s = new StringBuilder(b.getWidth() + "x" + b.getHeight());
    for (int i = 0; i < 4; i++) {
      int pixel = b.getPixel(i % 2 == 0 ? 8 : b.getWidth() - 8, i < 2 ? 8 : b.getHeight() - 8);
      s.append(' ');
      for (int shift = 16; shift >= 0; shift -= 8) s.append(Math.round((pixel >> shift & 0xFF) / 63.75f));
    }
    return s.toString();
  }

  private static void codecs() {
    MediaCodecList list = new MediaCodecList(0);
    for (String mime : new String[] {"video/x-vnd.on2.vp8", "video/x-vnd.on2.vp9", "video/av01", "video/hevc", "video/mp4v-es",
        "video/3gpp"}) {
      MediaCodecProbe.check(mime, () -> {
        String name = list.findDecoderForFormat(MediaFormat.createVideoFormat(mime, 176, 144));
        MediaCodec codec = MediaCodec.createByCodecName(name);
        MediaCodecInfo.CodecCapabilities caps = codec.getCodecInfo().getCapabilitiesForType(mime);
        codec.release();
        StringBuilder levels = new StringBuilder();
        for (Object level : caps.profileLevels) {
          levels.append(' ').append(Integer.toHexString((Integer) Reflect.get(level, "profile"))).append('/')
              .append(Integer.toHexString((Integer) Reflect.get(level, "level")));
        }
        return "1920x1080 → " + list.findDecoderForFormat(MediaFormat.createVideoFormat(mime, 1920, 1080)) + ", 4096x2176 → " + list.findDecoderForFormat(MediaFormat.createVideoFormat(mime, 4096, 2176))
            + ", 4098x64 → " + list.findDecoderForFormat(MediaFormat.createVideoFormat(mime, 4098, 64)) + ", profils/niveaux" + levels;
      });
    }
  }

  public static void main(String[] args) throws Exception {
    // MediaCodec's constructor takes the thread's looper for its EventHandler.
    Looper.prepareMainLooper();
    codecs();
    for (String file : CLIPS) {
      MediaCodecProbe.check(file, () -> {
        Pictures p = decode(file, 0, true, 0, null);
        return p.formats + ", " + p.times + " ms, " + Pictures.crcs(p.buffers) + ", Image identiques " + same(shown(p), p.images);
      });
      MediaCodecProbe.check(file + ", autres chemins", () -> {
        Pictures planar = decode(file, 0, false, 0, null), semi = decode(file, SEMI_PLANAR, true, 0, null);
        Pictures flushed = decode(file, 0, false, 3, null), async = decodeAsync(file);
        return "NV12 " + semi.formats + ", Image identiques " + same(shown(planar), semi.images) + " ; après flush " + flushed.formats
            + ", identiques " + same(planar.buffers, flushed.buffers) + " ; asynchrone " + async.formats + ", dans l'ordre " + async.ordered
            + ", identiques " + same(planar.buffers, async.buffers);
      });
    }
    MediaCodecProbe.check("couleurs de l'application, VP8 puis AV1", () ->
        decode(CLIPS[0], 0, false, 0, new int[] {4, 1, 3}).formats + " " + decode(CLIPS[2], 0, false, 0, new int[] {4, 1, 7}).formats);
    for (String file : OTHERS) {
      MediaCodecProbe.check(file, () -> {
        Pictures p = decode(file, 0, false, 0, null);
        return p.formats + ", " + Pictures.crcs(p.buffers);
      });
    }
  }

  // --- On six SurfaceViews -----------------------------------------------------------------------

  private static int finished;
  private static View done;  // a band under the pictures, purple once all were shown
  private static final String[] results = new String[QUADRANTS.length];

  private final int number;
  private MediaExtractor extractor;
  private MediaCodec codec;
  private String format = "aucun";
  private boolean more = true, ordered = true;
  private long first, last = -1;
  private int given, shown;

  private VideoCodecsProbe(int number) {
    this.number = number;
  }

  /** ProcessLauncher --probe: false leaves the application running. */
  public static Object run(Object application) throws Exception {
    // The one closest to the end is the key picture of its cue in WebM, as MatroskaExtractor seeks.
    List<String> files = new ArrayList<>(Arrays.asList(QUADRANTS));
    files.add(0, CLIPS[0]);
    for (String file : files) {
      MediaCodecProbe.check(file + ", MediaMetadataRetriever", () -> {
        try (MediaMetadataRetriever r = new MediaMetadataRetriever()) {
          r.setDataSource(Mp3Probe.DIRECTORY + file);
          return r.extractMetadata(18) + "x" + r.extractMetadata(19) + ", " + r.extractMetadata(9) + " ms, première "
              + corners(r.getFrameAtTime(0, 2)) + ", dernière " + corners(r.getFrameAtTime(1_900_000, 3));
        }
      });
    }
    Activity activity = VideoProbe.activity();
    LinearLayout rows = new LinearLayout((Context) activity);
    rows.setOrientation(1 /* VERTICAL */);
    for (int row = 0; row < QUADRANTS.length / 2; row++) {
      LinearLayout line = new LinearLayout((Context) activity);
      for (int column = 0; column < 2; column++) {
        SurfaceView view = new SurfaceView((Context) activity);
        view.getHolder().addCallback(new VideoCodecsProbe(row * 2 + column));
        line.addView(view, new LinearLayout.LayoutParams(0, -1 /* MATCH_PARENT */, 1));
      }
      rows.addView(line, new LinearLayout.LayoutParams(-1, 0, 1));
    }
    done = new View((Context) activity);
    rows.addView(done, new LinearLayout.LayoutParams(-1, 100, 0));
    Activity.class.getMethod("setContentView", View.class).invoke(activity, rows);
    return Boolean.FALSE;
  }

  @Override
  public void surfaceCreated(SurfaceHolder holder) {
    try {
      Handler main = new Handler(Looper.getMainLooper());
      MediaFormat[] track = new MediaFormat[1];
      extractor = open(QUADRANTS[number], track);
      codec = MediaCodec.createDecoderByType(track[0].getString("mime"));
      codec.setCallback(this, main);
      codec.configure(track[0], holder.getSurface(), null, 0);
      codec.setOnFrameRenderedListener(this, main);
      codec.start();
    } catch (Exception e) {
      System.out.println(QUADRANTS[number] + " : " + e);
    }
  }

  @Override
  public void surfaceChanged(SurfaceHolder holder, int format, int width, int height) {}

  @Override
  public void surfaceDestroyed(SurfaceHolder holder) {}

  @Override
  public void onInputBufferAvailable(MediaCodec codec, int index) {
    if (more) more = feed(extractor, codec, index);
  }

  @Override
  public void onOutputBufferAvailable(MediaCodec codec, int index, MediaCodec.BufferInfo info) {
    if (info.size == 0) {
      codec.releaseOutputBuffer(index, false);
      return;
    }
    if (given++ == 0) first = System.nanoTime() + 200_000_000L;
    codec.releaseOutputBuffer(index, first + info.presentationTimeUs * 1000);
  }

  @Override
  public void onOutputFormatChanged(MediaCodec codec, MediaFormat f) {
    format = VideoClip.describe(f);
  }

  @Override
  public void onError(MediaCodec codec, MediaCodec.CodecException e) {
    System.out.println(QUADRANTS[number] + " : erreur " + e);
  }

  // A picture may be dropped when the machine is late, never the last one.
  @Override
  public void onFrameRendered(MediaCodec codec, long presentationTimeUs, long nanoTime) {
    shown++;
    ordered &= presentationTimeUs > last && nanoTime >= first + presentationTimeUs * 1000;
    last = presentationTimeUs;
    if (presentationTimeUs < 1_900_000) return;
    results[number] = codec.getName() + " " + format + ", 20 images rendues " + (given == 20) + ", montrées " + (shown > 0 && shown <= 20)
        + ", à leur heure et dans l'ordre " + ordered;
    if (++finished < results.length) return;
    for (String s : results) System.out.println(s);
    done.setBackgroundColor(0xFF800080);
  }
}
