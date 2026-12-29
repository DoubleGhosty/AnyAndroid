package aa.host;

import android.graphics.Canvas;
import android.graphics.Paint;
import android.media.Image;
import android.media.MediaCodec;
import android.media.MediaCodecInfo;
import android.media.MediaCodecList;
import android.media.MediaExtractor;
import android.media.MediaFormat;
import android.media.MediaMuxer;
import android.opengl.EGL14;
import android.opengl.EGLExt;
import android.opengl.EGLSurface;
import android.os.Bundle;
import android.os.Handler;
import android.os.HandlerThread;
import android.os.Looper;
import android.view.Surface;
import java.nio.ByteBuffer;
import java.nio.ByteOrder;
import java.util.ArrayList;
import java.util.List;
import java.util.concurrent.CountDownLatch;
import java.util.concurrent.TimeUnit;

/**
 * Self-test of MediaCodec encoding (e2e host-media-encoder, host-media-encoder-hevc, host-media-encoder-gl): a tone and
 * pictures of four colours, encoded as an application does, written by MediaMuxer, then read back by
 * MediaExtractor and decoded by MediaCodec, whose sound and colours are compared with what was given. Without the
 * encoder (Media Foundation's), or without OpenGL for "gl", says so on a line beginning with "[SKIP]".
 */
public final class MediaEncoderProbe {
  private MediaEncoderProbe() {}

  // The framework's constants (not copied from the stubs, which declare no constant values).
  static final int CONFIGURE_ENCODE = 1;
  static final int KEY_FRAME = 1, CODEC_CONFIG = 2, END_OF_STREAM = 4;
  static final int I420 = 19, NV12 = 21, SURFACE = 0x7F000789, FLEXIBLE = 0x7F420888;
  static final int CQ = 0, VBR = 1, CBR = 2;
  static final String AVC = "video/avc", HEVC = "video/hevc", AAC = "audio/mp4a-latm";
  static final int WIDTH = 128, HEIGHT = 96;
  static final long PATIENCE_MS = 60000;

  // Top left, top right, bottom left, bottom right.
  static final int[] COLORS = {0xFFE02020, 0xFF20C040, 0xFF2040D0, 0xFFE0E0E0};
  static final int[] OTHERS = {0xFF20C0C0, 0xFFC0C020, 0xFF808080, 0xFFC020C0};

  static MediaFormat video(String mime, int color, int rate) {
    MediaFormat f = MediaFormat.createVideoFormat(mime, WIDTH, HEIGHT);
    f.setInteger("color-format", color);
    f.setInteger("bitrate", 400000);
    f.setInteger("frame-rate", rate);
    f.setInteger("i-frame-interval", 1);
    return f;
  }

  static MediaFormat aac(int rate, int channels, int bitrate) {
    MediaFormat f = MediaFormat.createAudioFormat(AAC, rate, channels);
    f.setInteger("bitrate", bitrate);
    return f;
  }

  /** What an encoder gave: its units, their times and flags, and its formats. */
  static final class Encoded {
    final List<byte[]> units = new ArrayList<>();
    final List<Long> times = new ArrayList<>();
    final List<Integer> flags = new ArrayList<>();
    MediaFormat format;
    int formats, configs, configSize;
    boolean ended;

    boolean take(MediaCodec codec, int index, MediaCodec.BufferInfo info) {
      if ((info.flags & CODEC_CONFIG) != 0) {
        configs++;
        configSize = info.size;
      } else if (info.size > 0) {
        byte[] unit = new byte[info.size];
        ByteBuffer b = codec.getOutputBuffer(index);
        b.position(info.offset);
        b.get(unit);
        units.add(unit);
        times.add(info.presentationTimeUs);
        flags.add(info.flags);
      }
      if ((info.flags & END_OF_STREAM) != 0) ended = true;
      return ended;
    }

    int bytes() {
      int n = 0;
      for (byte[] u : units) n += u.length;
      return n;
    }

    String keys() {
      StringBuilder b = new StringBuilder();
      for (int i = 0; i < flags.size(); i++) {
        if ((flags.get(i) & KEY_FRAME) != 0) b.append(b.length() > 0 ? "," : "").append(i);
      }
      return b.toString();
    }
  }

  /** One dequeueOutputBuffer; whether something came. */
  static boolean drain(MediaCodec codec, Encoded out, long timeoutUs) {
    MediaCodec.BufferInfo info = new MediaCodec.BufferInfo();
    int index = codec.dequeueOutputBuffer(info, timeoutUs);
    if (index == MediaCodecProbe.OUTPUT_FORMAT_CHANGED) {
      out.formats++;
      out.format = codec.getOutputFormat();
      return true;
    }
    if (index < 0) return index != MediaCodecProbe.TRY_AGAIN_LATER;
    out.take(codec, index, info);
    codec.releaseOutputBuffer(index, false);
    return true;
  }

  static void drainToEnd(MediaCodec codec, Encoded out) {
    long until = System.nanoTime() + PATIENCE_MS * 1000000;
    while (!out.ended) {
      drain(codec, out, 100000);
      if (System.nanoTime() > until) throw new IllegalStateException("la fin n'arrive pas : " + out.units.size() + " unités");
    }
  }

  interface Filler {
    /** Fills the input buffer `index` for the picture `n`; its size. */
    int fill(MediaCodec codec, int index, int n);
  }

  interface Between {
    void before(MediaCodec codec, int n);
  }

  /** The documentation's synchronous loop. */
  static Encoded encode(MediaCodec codec, int count, long stepUs, Filler filler, Between between) {
    Encoded out = new Encoded();
    int next = 0;
    long until = System.nanoTime() + PATIENCE_MS * 1000000;
    while (!out.ended) {
      if (next <= count) {
        int index = codec.dequeueInputBuffer(10000);
        if (index >= 0) {
          if (next < count) {
            if (between != null) between.before(codec, next);
            int size = filler.fill(codec, index, next);
            codec.queueInputBuffer(index, 0, size, next * stepUs, 0);
          } else {
            codec.queueInputBuffer(index, 0, 0, next * stepUs, END_OF_STREAM);
          }
          next++;
        }
      }
      while (drain(codec, out, next > count ? 10000 : 0)) {
        if (out.ended) break;
      }
      if (System.nanoTime() > until) throw new IllegalStateException("l'encodeur ne finit pas");
    }
    return out;
  }

  // --- Pictures -------------------------------------------------------------------------------------

  static int quadrant(int x, int y) {
    return (y < HEIGHT / 2 ? 0 : 2) + (x < WIDTH / 2 ? 0 : 1);
  }

  /** BT.601, limited range: {Y, Cb, Cr}. */
  static int[] yuv(int color) {
    double r = color >> 16 & 255, g = color >> 8 & 255, b = color & 255;
    return new int[] {
      (int) Math.round(16 + (65.481 * r + 128.553 * g + 24.966 * b) / 255),
      (int) Math.round(128 + (-37.797 * r - 74.203 * g + 112.0 * b) / 255),
      (int) Math.round(128 + (112.0 * r - 93.786 * g - 18.214 * b) / 255)
    };
  }

  static byte[] picture(int[] colors, boolean nv12) {
    byte[] out = new byte[WIDTH * HEIGHT * 3 / 2];
    int[][] c = new int[4][];
    for (int i = 0; i < 4; i++) c[i] = yuv(colors[i]);
    for (int y = 0; y < HEIGHT; y++) {
      for (int x = 0; x < WIDTH; x++) out[y * WIDTH + x] = (byte) c[quadrant(x, y)][0];
    }
    int luma = WIDTH * HEIGHT, chroma = luma / 4;
    for (int y = 0; y < HEIGHT / 2; y++) {
      for (int x = 0; x < WIDTH / 2; x++) {
        int[] of = c[quadrant(2 * x, 2 * y)];
        int at = y * (WIDTH / 2) + x;
        out[nv12 ? luma + 2 * at : luma + at] = (byte) of[1];
        out[nv12 ? luma + 2 * at + 1 : luma + chroma + at] = (byte) of[2];
      }
    }
    return out;
  }

  static int fill(MediaCodec codec, int index, byte[] data) {
    ByteBuffer b = codec.getInputBuffer(index);
    b.clear();
    b.put(data);
    return data.length;
  }

  /** By getInputImage, whatever the layout. */
  static int fillImage(MediaCodec codec, int index, int[] colors) {
    Image image = codec.getInputImage(index);
    Image.Plane[] planes = image.getPlanes();
    for (int p = 0; p < 3; p++) {
      ByteBuffer b = planes[p].getBuffer();
      int step = p == 0 ? 1 : 2;
      for (int y = 0; y < image.getHeight() / step; y++) {
        for (int x = 0; x < image.getWidth() / step; x++) {
          b.put(y * planes[p].getRowStride() + x * planes[p].getPixelStride(), (byte) yuv(colors[quadrant(x * step, y * step)])[p]);
        }
      }
    }
    return WIDTH * HEIGHT * 3 / 2;
  }

  static int colorDistance(Image image, int[] colors) {
    int worst = 0;
    for (int q = 0; q < 4; q++) {
      int x = (q % 2 * 2 + 1) * WIDTH / 4, y = (q / 2 * 2 + 1) * HEIGHT / 4;
      int[] want = yuv(colors[q]);
      for (int p = 0; p < 3; p++) {
        Image.Plane plane = image.getPlanes()[p];
        int step = p == 0 ? 1 : 2;
        int got = plane.getBuffer().get(y / step * plane.getRowStride() + x / step * plane.getPixelStride()) & 255;
        worst = Math.max(worst, Math.abs(got - want[p]));
      }
    }
    return worst;
  }

  // --- There and back -------------------------------------------------------------------------------

  static String write(String name, Encoded e) throws Exception {
    String path = "/data/local/tmp/" + name;
    MediaMuxer muxer = new MediaMuxer(path, 0);
    int track = muxer.addTrack(e.format);
    muxer.start();
    MediaCodec.BufferInfo info = new MediaCodec.BufferInfo();
    for (int i = 0; i < e.units.size(); i++) {
      info.offset = 0;
      info.size = e.units.get(i).length;
      info.presentationTimeUs = e.times.get(i);
      info.flags = e.flags.get(i);
      muxer.writeSampleData(track, ByteBuffer.wrap(e.units.get(i)), info);
    }
    muxer.stop();
    muxer.release();
    return path;
  }

  interface Decoded {
    void buffer(MediaCodec codec, int index, MediaCodec.BufferInfo info);
  }

  static void decode(String path, Decoded sink) throws Exception {
    decode(path, 0, sink);
  }

  static void decode(String path, int track, Decoded sink) throws Exception {
    MediaExtractor x = MediaExtractorProbe.open(path);
    x.selectTrack(track);
    MediaFormat format = x.getTrackFormat(track);
    MediaCodec codec = MediaCodec.createDecoderByType(format.getString("mime"));
    codec.configure(format, null, null, 0);
    codec.start();
    MediaCodec.BufferInfo info = new MediaCodec.BufferInfo();
    boolean fed = false;
    long until = System.nanoTime() + PATIENCE_MS * 1000000;
    while ((info.flags & END_OF_STREAM) == 0) {
      int in = fed ? -1 : codec.dequeueInputBuffer(10000);
      if (in >= 0) {
        int n = x.readSampleData(codec.getInputBuffer(in), 0);
        fed = n < 0;
        codec.queueInputBuffer(in, 0, Math.max(n, 0), Math.max(x.getSampleTime(), 0), fed ? END_OF_STREAM : 0);
        x.advance();
      }
      int out = codec.dequeueOutputBuffer(info, 10000);
      if (out >= 0) {
        if (info.size > 0) sink.buffer(codec, out, info);
        codec.releaseOutputBuffer(out, false);
      } else {
        info.flags = 0;
      }
      if (System.nanoTime() > until) throw new IllegalStateException("le décodeur ne finit pas");
    }
    codec.stop();
    codec.release();
    x.release();
  }

  /** The pictures of a file against the colours they had; the first `change` have COLORS, the others OTHERS. */
  static String pictures(String path, int change) throws Exception {
    int[] count = {0}, worst = {0};
    StringBuilder times = new StringBuilder();
    decode(path, (codec, index, info) -> {
      worst[0] = Math.max(worst[0], colorDistance(codec.getOutputImage(index), count[0] < change ? COLORS : OTHERS));
      times.append(times.length() > 0 ? "," : "").append(info.presentationTimeUs / 1000);
      count[0]++;
    });
    return count[0] + " images relues (ms " + times + "), couleurs " + (worst[0] <= 10 ? "tenues" : "à " + worst[0] + " près");
  }

  static String formatOf(Encoded e) {
    MediaFormat f = e.format;
    return f.getString("mime") + " " + f.getInteger("width") + "x" + f.getInteger("height") + " débit " + f.getInteger("bitrate") + " cadence "
        + f.getInteger("frame-rate") + " csd-0 " + (f.containsKey("csd-0") && f.getByteBuffer("csd-0").remaining() > 8) + " csd-1 "
        + f.containsKey("csd-1") + ", " + e.formats + " format, " + e.configs + " configuration";
  }

  static String fed(String mime, int color, Filler filler, String name) throws Exception {
    MediaCodec codec = MediaCodec.createEncoderByType(mime);
    codec.configure(video(mime, color, 10), null, null, CONFIGURE_ENCODE);
    codec.start();
    Encoded e = encode(codec, 12, 100000, filler, null);
    codec.stop();
    codec.release();
    return formatOf(e) + " ; " + e.units.size() + " unités, clés " + e.keys() + " ; " + pictures(write(name, e), 6);
  }

  // --- The tests ------------------------------------------------------------------------------------

  static void capabilities(MediaCodecList list) {
    MediaCodecProbe.check("capacités de l'encodeur H.264", () -> {
      MediaCodecInfo info = info(list, "c2.android.avc.encoder");
      MediaCodecInfo.CodecCapabilities c = info.getCapabilitiesForType(AVC);
      StringBuilder b = new StringBuilder("encodeur " + info.isEncoder() + ", profils");
      for (MediaCodecInfo.CodecProfileLevel p : c.profileLevels) b.append(" ").append(p.profile).append("@").append(p.level);
      b.append(", couleurs");
      for (int color : c.colorFormats) b.append(" ").append(Integer.toHexString(color));
      MediaCodecInfo.VideoCapabilities v = c.getVideoCapabilities();
      return b + ", largeur " + v.getSupportedWidths() + ", hauteur " + v.getSupportedHeights() + ", débit " + v.getBitrateRange() + ", 16x16 "
          + v.isSizeSupported(16, 16) + ", 1920x1080 " + v.isSizeSupported(1920, 1080) + ", CQ VBR CBR "
          + c.getEncoderCapabilities().isBitrateModeSupported(CQ) + " " + c.getEncoderCapabilities().isBitrateModeSupported(VBR) + " "
          + c.getEncoderCapabilities().isBitrateModeSupported(CBR);
    });
    MediaCodecProbe.check("capacités de l'encodeur AAC", () -> {
      MediaCodecInfo.CodecCapabilities c = info(list, "c2.android.aac.encoder").getCapabilitiesForType(AAC);
      MediaCodecInfo.AudioCapabilities a = c.getAudioCapabilities();
      return "cadences " + java.util.Arrays.toString(a.getSupportedSampleRates()) + ", voies " + a.getMaxInputChannelCount() + ", débit "
          + a.getBitrateRange() + ", décodeur " + (c.getEncoderCapabilities() == null);
    });
    MediaCodecProbe.check("findEncoderForFormat", () -> {
      MediaFormat f = MediaFormat.createVideoFormat(AVC, 1280, 720);
      return "H.264 " + list.findEncoderForFormat(f) + ", trop grand " + list.findEncoderForFormat(MediaFormat.createVideoFormat(AVC, 8192, 8192))
          + ", AAC " + list.findEncoderForFormat(aac(44100, 2, 128000)) + ", AAC 8000 Hz " + list.findEncoderForFormat(aac(8000, 1, 16000)) + ", VP9 "
          + list.findEncoderForFormat(MediaFormat.createVideoFormat("video/x-vnd.on2.vp9", 320, 240));
    });
  }

  static MediaCodecInfo info(MediaCodecList list, String name) {
    for (MediaCodecInfo i : list.getCodecInfos()) {
      if (i.getName().equals(name)) return i;
    }
    return null;
  }

  /** One second of a sine of 1000 Hz, half of full scale, stereo, and what comes back of it. */
  static String sound() throws Exception {
    final int rate = 44100, perBuffer = 1024;
    MediaCodec codec = MediaCodec.createEncoderByType(AAC);
    codec.configure(aac(rate, 2, 128000), null, null, CONFIGURE_ENCODE);
    MediaFormat in = codec.getInputFormat();
    codec.start();
    Encoded e = encode(codec, 43, perBuffer * 1000000L / rate, (c, index, n) -> {
      ByteBuffer b = c.getInputBuffer(index).order(ByteOrder.LITTLE_ENDIAN);
      b.clear();
      for (int i = 0; i < perBuffer; i++) {
        short v = (short) (16384 * Math.sin(2 * Math.PI * 1000 * (n * perBuffer + i) / rate));
        b.putShort(v).putShort(v);
      }
      return perBuffer * 4;
    }, null);
    codec.release();
    int[] seen = {0, 0};
    double[] energy = {0};
    int[] previous = {0}, counted = {0};
    decode(write("son.m4a", e), (c, index, info) -> {
      ByteBuffer b = c.getOutputBuffer(index).order(ByteOrder.LITTLE_ENDIAN);
      for (int at = info.offset; at < info.offset + info.size; at += 4) {
        int v = b.getShort(at);
        // The middle: 32768 samples after the encoder's delay.
        if (seen[0] >= 4096 && seen[0] < 4096 + 32768) {
          energy[0] += (double) v * v;
          if (previous[0] < 0 && v >= 0) seen[1]++;
          counted[0]++;
        }
        previous[0] = v;
        seen[0]++;
      }
    });
    double level = Math.sqrt(energy[0] / counted[0]), frequency = seen[1] * (double) rate / counted[0];
    ByteBuffer asc = e.format.getByteBuffer("csd-0");
    boolean steady = true;
    for (int i = 1; i < e.times.size(); i++) steady &= Math.abs(e.times.get(i) - e.times.get(i - 1) - 23220) <= 40;
    return "entrée " + in.getString("mime") + " " + in.getInteger("sample-rate") + " Hz, " + in.getInteger("channel-count") + " voies ; sortie "
        + e.format.getString("mime") + " débit " + e.format.getInteger("bitrate") + " profil " + e.format.getInteger("profile") + " csd-0 "
        + Integer.toHexString(asc.get(0) & 255) + " " + Integer.toHexString(asc.get(1) & 255) + ", " + e.configs + " configuration ; temps réguliers "
        + steady + ", premier " + e.times.get(0) + " ; tout le son " + (seen[0] >= 43 * perBuffer) + ", fréquence "
        + (Math.abs(frequency - 1000) < 5 ? "tenue" : "" + frequency) + ", niveau "
        + (Math.abs(level - 16384 / Math.sqrt(2)) < 300 ? "tenu" : "" + level);
  }

  static byte[] noise(int seed) {
    byte[] out = new byte[WIDTH * HEIGHT * 3 / 2];
    java.util.Random random = new java.util.Random(seed);
    for (int i = 0; i < WIDTH * HEIGHT; i++) out[i] = (byte) (112 + random.nextInt(32));
    for (int i = WIDTH * HEIGHT; i < out.length; i++) out[i] = (byte) 128;
    return out;
  }

  static int bytesBetween(Encoded e, int from, int to) {
    int n = 0;
    for (int i = from; i < to; i++) n += e.units.get(i).length;
    return n;
  }

  static String parameters() throws Exception {
    MediaCodec codec = MediaCodec.createEncoderByType(AVC);
    MediaFormat f = video(AVC, I420, 30);
    f.setInteger("bitrate-mode", CBR);
    f.setInteger("bitrate", 800000);
    f.setInteger("i-frame-interval", 10);
    codec.configure(f, null, null, CONFIGURE_ENCODE);
    codec.start();
    Encoded e = encode(codec, 120, 33333, (c, index, n) -> fill(c, index, noise(n)), (c, n) -> {
      Bundle b = new Bundle();
      if (n == 25) b.putInt("request-sync", 0);
      if (n == 60) b.putInt("video-bitrate", 200000);
      if (n == 25 || n == 60) c.setParameters(b);
    });
    codec.release();
    int fast = bytesBetween(e, 30, 60) * 8, slow = bytesBetween(e, 90, 120) * 8;
    return e.units.size() + " unités, clés " + e.keys() + " ; débit de 800000 " + (fast > 560000 && fast < 1040000 ? "tenu" : "" + fast)
        + ", puis de 200000 " + (slow > 120000 && slow < 300000 ? "tenu" : "" + slow);
  }

  static String asynchronous() throws Exception {
    HandlerThread thread = new HandlerThread("encodeur");
    thread.start();
    MediaCodec codec = MediaCodec.createEncoderByType(AVC);
    Encoded e = new Encoded();
    CountDownLatch done = new CountDownLatch(1);
    String[] error = {null};
    byte[] first = picture(COLORS, true), second = picture(OTHERS, true);
    codec.setCallback(new MediaCodec.Callback() {
      int next;

      @Override
      public void onInputBufferAvailable(MediaCodec c, int index) {
        if (next > 12) return;
        int size = next < 12 ? fill(c, index, next < 6 ? first : second) : 0;
        c.queueInputBuffer(index, 0, size, next * 100000L, next < 12 ? 0 : END_OF_STREAM);
        next++;
      }

      @Override
      public void onOutputBufferAvailable(MediaCodec c, int index, MediaCodec.BufferInfo info) {
        boolean ended = e.take(c, index, info);
        c.releaseOutputBuffer(index, false);
        if (ended) done.countDown();
      }

      @Override
      public void onError(MediaCodec c, MediaCodec.CodecException x) {
        error[0] = x.getMessage();
        done.countDown();
      }

      @Override
      public void onOutputFormatChanged(MediaCodec c, MediaFormat format) {
        e.formats++;
        e.format = format;
      }
    }, new Handler(thread.getLooper()));
    codec.configure(video(AVC, NV12, 10), null, null, CONFIGURE_ENCODE);
    codec.start();
    boolean ended = done.await(PATIENCE_MS, TimeUnit.MILLISECONDS);
    codec.release();
    thread.quitSafely();
    if (!ended || error[0] != null) return "erreur : " + error[0];
    return formatOf(e) + " ; " + e.units.size() + " unités, clés " + e.keys() + " ; " + pictures(write("async.mp4", e), 6);
  }

  // --- Input surfaces -------------------------------------------------------------------------------

  static void draw(Surface surface, int[] colors) {
    Canvas canvas = surface.lockCanvas(null);
    Paint paint = new Paint();
    int w = canvas.getWidth(), h = canvas.getHeight();
    for (int q = 0; q < 4; q++) {
      paint.setColor(colors[q]);
      canvas.drawRect(q % 2 * w / 2, q / 2 * h / 2, (q % 2 + 1) * w / 2, (q / 2 + 1) * h / 2, paint);
    }
    surface.unlockCanvasAndPost(canvas);
  }

  /** Twelve pictures by a Canvas, without waiting for the encoder. The times are those of the clock. */
  static String byCanvas(MediaCodec codec, Surface surface, String name) throws Exception {
    codec.start();
    long before = System.nanoTime() / 1000;
    Encoded e = new Encoded();
    Thread drawer = new Thread(() -> {
      for (int i = 0; i < 12; i++) draw(surface, i < 6 ? COLORS : OTHERS);
      codec.signalEndOfInputStream();
    });
    drawer.start();
    drainToEnd(codec, e);
    drawer.join();
    long after = System.nanoTime() / 1000;
    codec.stop();
    boolean ordered = e.times.get(0) >= before && e.times.get(e.times.size() - 1) <= after;
    for (int i = 1; i < e.times.size(); i++) ordered &= e.times.get(i) > e.times.get(i - 1);
    String read = pictures(write(name, e), 6);
    return e.units.size() + " unités, heures de l'horloge " + ordered + " ; " + read.replaceAll(" \\(ms [^)]*\\)", "");
  }

  static void surfaces() {
    MediaCodecProbe.check("surface d'entrée, par Canvas", () -> {
      MediaCodec codec = MediaCodec.createEncoderByType(AVC);
      codec.configure(video(AVC, SURFACE, 10), null, null, CONFIGURE_ENCODE);
      Surface surface = codec.createInputSurface();
      String out = byCanvas(codec, surface, "canvas.mp4");
      codec.release();
      out += " ; après : " + MediaCodecProbe.thrown(() -> {
        draw(surface, COLORS);
        return "dessinée";
      });
      surface.release();
      return out;
    });
    MediaCodecProbe.check("surface persistante, deux encodeurs de suite", () -> {
      Surface surface = MediaCodec.createPersistentInputSurface();
      StringBuilder b = new StringBuilder("valide " + surface.isValid());
      for (int i = 0; i < 2; i++) {
        MediaCodec codec = MediaCodec.createEncoderByType(AVC);
        codec.configure(video(AVC, SURFACE, 10), null, null, CONFIGURE_ENCODE);
        codec.setInputSurface(surface);
        b.append(" ; ").append(byCanvas(codec, surface, "persistante" + i + ".mp4"));
        codec.release();
      }
      surface.release();
      MediaCodec codec = MediaCodec.createEncoderByType(AVC);
      codec.configure(video(AVC, SURFACE, 10), null, null, CONFIGURE_ENCODE);
      b.append(" ; relâchée : ").append(MediaCodecProbe.thrown(() -> {
        codec.setInputSurface(surface);
        return "acceptée";
      }));
      codec.release();
      return b;
    });
    MediaCodecProbe.check("surface d'entrée, règles", () -> {
      MediaCodec codec = MediaCodec.createEncoderByType(AVC);
      StringBuilder b = new StringBuilder("avant configure ").append(MediaCodecProbe.thrown(codec::createInputSurface));
      codec.configure(video(AVC, SURFACE, 10), null, null, CONFIGURE_ENCODE);
      Surface surface = codec.createInputSurface();
      codec.start();
      b.append(", après start ").append(MediaCodecProbe.thrown(codec::createInputSurface));
      b.append(", dequeueInputBuffer ").append(MediaCodecProbe.thrown(() -> codec.dequeueInputBuffer(0)));
      codec.signalEndOfInputStream();
      b.append(", seconde fin ").append(MediaCodecProbe.thrown(() -> {
        codec.signalEndOfInputStream();
        return "acceptée";
      }));
      Encoded e = new Encoded();
      drainToEnd(codec, e);
      b.append(", fin sans image ").append(e.units.size());
      codec.release();
      surface.release();
      MediaCodec other = MediaCodec.createEncoderByType(AVC);
      other.configure(video(AVC, I420, 10), null, null, CONFIGURE_ENCODE);
      other.start();
      b.append(", fin sans surface ").append(MediaCodecProbe.thrown(() -> {
        other.signalEndOfInputStream();
        return "acceptée";
      }));
      other.release();
      return b;
    });
    // An encoder let go while a producer waits for room in its queue: neither stays stuck.
    MediaCodecProbe.check("relâché pendant que l'on dessine", () -> {
      MediaCodec codec = MediaCodec.createEncoderByType(AVC);
      codec.configure(video(AVC, SURFACE, 10), null, null, CONFIGURE_ENCODE);
      Surface surface = codec.createInputSurface();
      codec.start();
      int[] drawn = {0};
      Thread drawer = new Thread(() -> {
        try {
          for (int i = 0; i < 200; i++) {
            draw(surface, COLORS);
            synchronized (drawn) {
              drawn[0]++;
              drawn.notifyAll();
            }
          }
        } catch (RuntimeException gone) { // the surface is abandoned
        }
      });
      drawer.start();
      synchronized (drawn) {
        while (drawn[0] < 8) drawn.wait(1000);
      }
      codec.release();
      drawer.join(PATIENCE_MS);
      return "le fil a fini " + !drawer.isAlive();
    });
  }

  static String configured(String mime, MediaFormat f, int flags) throws Exception {
    MediaCodec codec = MediaCodec.createEncoderByType(mime);
    String out = MediaCodecProbe.thrown(() -> {
      codec.configure(f, null, null, flags);
      return "accepté";
    });
    codec.release();
    return out;
  }

  static MediaFormat without(MediaFormat f, String mime, String key) {
    MediaFormat out = MediaFormat.createVideoFormat(mime, WIDTH, HEIGHT);
    for (String k : new String[] {"color-format", "bitrate", "frame-rate", "i-frame-interval"}) {
      if (!k.equals(key)) out.setInteger(k, f.getInteger(k));
    }
    return out;
  }

  static MediaFormat with(MediaFormat f, String key, int value) {
    f.setInteger(key, value);
    return f;
  }

  static void refusals() {
    MediaCodecProbe.check("formats refusés", () -> {
      MediaFormat f = video(AVC, I420, 10);
      return "sans débit " + configured(AVC, without(f, AVC, "bitrate"), 1) + ", sans cadence " + configured(AVC, without(f, AVC, "frame-rate"), 1)
          + ", sans intervalle de clés " + configured(AVC, without(f, AVC, "i-frame-interval"), 1) + ", couleur inconnue "
          + configured(AVC, video(AVC, 12345, 10), 1) + ", 16x16 " + configured(AVC, with(with(video(AVC, I420, 10), "width", 16), "height", 16), 1)
          + ", AAC 8000 Hz " + configured(AAC, aac(8000, 1, 16000), 1) + ", AAC sans débit "
          + configured(AAC, MediaFormat.createAudioFormat(AAC, 44100, 1), 1) + ", HE-AAC " + configured(AAC, with(aac(44100, 2, 48000), "aac-profile", 5), 1);
    });
    MediaCodecProbe.check("sens du codec", () -> {
      MediaCodec decoder = MediaCodec.createDecoderByType(AVC);
      String out = "encodeur sans CONFIGURE_FLAG_ENCODE " + configured(AVC, video(AVC, I420, 10), 0) + ", décodeur avec "
          + MediaCodecProbe.thrown(() -> {
            decoder.configure(MediaFormat.createVideoFormat(AVC, WIDTH, HEIGHT), null, null, 1);
            return "accepté";
          });
      decoder.release();
      return out + ", type sans encodeur " + MediaCodecProbe.thrown(() -> MediaCodec.createEncoderByType("video/x-vnd.on2.vp9")) + ", par son nom "
          + MediaCodec.createByCodecName("c2.android.avc.encoder").getCodecInfo().isEncoder();
    });
  }

  /** Pictures drawn by OpenGL, with the times the application gives them. */
  static void gl() throws Exception {
    OffscreenGl gl = OffscreenGl.create(16);
    if (gl == null) {
      System.out.println("[SKIP] pas de pilote OpenGL");
      return;
    }
    MediaCodecProbe.check("surface d'entrée, par OpenGL", () -> {
      MediaCodec codec = MediaCodec.createEncoderByType(AVC);
      codec.configure(video(AVC, SURFACE, 10), null, null, CONFIGURE_ENCODE);
      Surface surface = codec.createInputSurface();
      EGLSurface window = EGL14.eglCreateWindowSurface(gl.display, gl.config, surface, new int[] {OffscreenGl.EGL_NONE}, 0);
      codec.start();
      EGL14.eglMakeCurrent(gl.display, window, window, gl.context);
      Encoded e = new Encoded();
      for (int i = 0; i < 12; i++) {
        OffscreenGl.clearQuadrants(WIDTH, HEIGHT, i < 6 ? COLORS : OTHERS);
        EGLExt.eglPresentationTimeANDROID(gl.display, window, 1000000L * (i * i * 10 + 5));
        EGL14.eglSwapBuffers(gl.display, window);
        while (drain(codec, e, 0)) {
        }
      }
      codec.signalEndOfInputStream();
      drainToEnd(codec, e);
      gl.makeCurrent();
      EGL14.eglDestroySurface(gl.display, window);
      codec.release();
      surface.release();
      StringBuilder times = new StringBuilder();
      for (long t : e.times) times.append(" ").append(t);
      return e.units.size() + " unités, temps" + times + " ; " + pictures(write("gl.mp4", e), 6);
    });
  }

  static void pictures(String mime) {
    byte[][] planar = {picture(COLORS, false), picture(OTHERS, false)}, nv12 = {picture(COLORS, true), picture(OTHERS, true)};
    MediaCodecProbe.check("images I420", () -> fed(mime, I420, (c, i, n) -> fill(c, i, planar[n / 6]), "i420.mp4"));
    MediaCodecProbe.check("images NV12", () -> fed(mime, NV12, (c, i, n) -> fill(c, i, nv12[n / 6]), "nv12.mp4"));
    MediaCodecProbe.check("images flexibles, par getInputImage", () -> fed(mime, FLEXIBLE, (c, i, n) -> fillImage(c, i, n < 6 ? COLORS : OTHERS), "flexible.mp4"));
    MediaCodecProbe.check("getInputImage en NV12", () -> fed(mime, NV12, (c, i, n) -> fillImage(c, i, n < 6 ? COLORS : OTHERS), "image.mp4"));
  }

  public static void main(String[] args) throws Exception {
    String what = args.length > 0 ? args[0] : "";
    Looper.prepareMainLooper();
    MediaCodecList list = new MediaCodecList(0);
    boolean hevc = what.equals("hevc");
    if (info(list, hevc ? "c2.android.hevc.encoder" : "c2.android.avc.encoder") == null || info(list, "c2.android.aac.encoder") == null) {
      System.out.println("[SKIP] pas d'encodeur " + (hevc ? "HEVC" : "AAC ou H.264") + " (Media Foundation)");
      return;
    }
    if (what.equals("gl")) {
      gl();
    } else if (hevc) {
      pictures(HEVC);
    } else {
      capabilities(list);
      MediaCodecProbe.check("son", MediaEncoderProbe::sound);
      pictures(AVC);
      MediaCodecProbe.check("asynchrone", MediaEncoderProbe::asynchronous);
      MediaCodecProbe.check("débit et image clé demandés", MediaEncoderProbe::parameters);
      surfaces();
      refusals();
    }
    System.out.println("fin");
  }
}
