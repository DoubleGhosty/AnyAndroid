package aa.host;

import android.media.Image;
import android.media.MediaCodec;
import android.media.MediaCodecInfo;
import android.media.MediaCodecList;
import android.media.MediaFormat;
import android.os.Handler;
import android.os.HandlerThread;
import android.os.Looper;
import java.io.ByteArrayOutputStream;
import java.nio.ByteBuffer;
import java.util.ArrayList;
import java.util.List;
import java.util.concurrent.CountDownLatch;
import java.util.concurrent.TimeUnit;
import java.util.zip.CRC32;

/**
 * Self-test of MediaCodec decoding (e2e host-media-codec): the real MediaCodec, MediaCodecList and
 * MediaCodecInfo of Android 17 over the bridge's codecs (Media Foundation's AAC and H.264
 * decoders; the MP3 one is Mp3Probe's, the AMR ones AmrProbe's, the Vorbis and raw ones OggWavProbe's), fed as an application fed
 * by MediaExtractor would feed them. The samples are the
 * bytes of tests/e2e/data/media (made by FFmpeg, see tests/unit/test_media_codec.cpp): an ADTS
 * stream (AAC LC, mono, 44.1 kHz, a 440 Hz tone, ten frames) and an Annex B H.264 stream (80x60,
 * five pictures, one access unit delimiter each). Without Media Foundation, says so on one line
 * beginning with "[SKIP]".
 */
public final class MediaCodecProbe {
  private MediaCodecProbe() {}

  // MediaCodec's constants (not copied from the stubs, which declare no constant values).
  static final int TRY_AGAIN_LATER = -1;
  static final int OUTPUT_FORMAT_CHANGED = -2;
  static final int OUTPUT_BUFFERS_CHANGED = -3;
  static final int FLAG_CODEC_CONFIG = 2;
  static final int FLAG_END_OF_STREAM = 4;
  static final int COLOR_FORMAT_YUV420_SEMIPLANAR = 21;
  static final int ALL_CODECS = 1;

  static void check(String label, java.util.concurrent.Callable<Object> body) {
    String out;
    try {
      out = String.valueOf(body.call());
    } catch (Throwable t) {
      out = t.getClass().getName() + ": " + t.getMessage();
    }
    System.out.println(label + " : " + out);
  }

  /** The class of what `body` throws, or its answer. */
  static String thrown(java.util.concurrent.Callable<Object> body) {
    try {
      return "→ " + body.call();
    } catch (Throwable t) {
      return t.getClass().getSimpleName();
    }
  }

  /** tests/e2e/data/media/sine440-mono-44k.aac. */
  static final String AAC =
      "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"
      + "of+E+/A=";

  /** tests/e2e/data/media/testsrc2-80x60.h264. */
  static final String H264 =
      "AAAAAQkQAAAAAWdCwArZBSfvARAAAAMAEAAAAwFA8SJkgAAAAAFoy4PLIAAAAQYF//9p3EXpvebZSLeWLNgg2SPu73gyNjQg"
      + "LSBjb3JlIDE2NSByMzIyMyAwNDgwY2IwIC0gSC4yNjQvTVBFRy00IEFWQyBjb2RlYyAtIENvcHlsZWZ0IDIwMDMtMjAyNSAt"
      + "IGh0dHA6Ly93d3cudmlkZW9sYW4ub3JnL3gyNjQuaHRtbCAtIG9wdGlvbnM6IGNhYmFjPTAgcmVmPTMgZGVibG9jaz0xOjA6"
      + "MCBhbmFseXNlPTB4MToweDExMSBtZT1oZXggc3VibWU9NyBwc3k9MSBwc3lfcmQ9MS4wMDowLjAwIG1peGVkX3JlZj0xIG1l"
      + "X3JhbmdlPTE2IGNocm9tYV9tZT0xIHRyZWxsaXM9MSA4eDhkY3Q9MCBjcW09MCBkZWFkem9uZT0yMSwxMSBmYXN0X3Bza2lw"
      + "PTEgY2hyb21hX3FwX29mZnNldD0tMiB0aHJlYWRzPTIgbG9va2FoZWFkX3RocmVhZHM9MSBzbGljZWRfdGhyZWFkcz0wIG5y"
      + "PTAgZGVjaW1hdGU9MSBpbnRlcmxhY2VkPTAgYmx1cmF5X2NvbXBhdD0wIGNvbnN0cmFpbmVkX2ludHJhPTAgYmZyYW1lcz0w"
      + "IHdlaWdodHA9MCBrZXlpbnQ9NSBrZXlpbnRfbWluPTEgc2NlbmVjdXQ9NDAgaW50cmFfcmVmcmVzaD0wIHJjX2xvb2thaGVh"
      + "ZD01IHJjPWNyZiBtYnRyZWU9MSBjcmY9MjMuMCBxY29tcD0wLjYwIHFwbWluPTAgcXBtYXg9NjkgcXBzdGVwPTQgaXBfcmF0"
      + "aW89MS40MCBhcT0xOjEuMDAAgAAAAWWIhDfEIirAwIX4CFMiAAEAmtQYYADxeM6MaOgX3f/iYEJMRzVq91GJHJ3vXJpExlzE"
      + "yoL7O/xPsllmQ+RyM/+wQNPipYNpU/31w1DCcnzePV66nDF5Hlaer0gA0jMkcD+/v/bB52dK4EjP/vggADAAwUyEAj0A4AE+"
      + "ZhVmOgQi+lNRwHccoyRtxAc3/+04BXENrEaQAbriiqxxDzdowqGuZRU71gIRj/78pHt3wsT3d9EVAR9rtThwGkyIwu/8T/4O"
      + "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";

  static byte[] sample(String base64) {
    return java.util.Base64.getDecoder().decode(base64);
  }

  // --- The samples, as an extractor hands them over -------------------------------------------

  /** ADTS frames without their header, and the AudioSpecificConfig the first header gives. */
  static List<byte[]> adtsFrames(byte[] file, ByteArrayOutputStream asc) {
    List<byte[]> frames = new ArrayList<>();
    int at = 0;
    while (at + 7 <= file.length && (file[at] & 0xFF) == 0xFF && (file[at + 1] & 0xF0) == 0xF0) {
      int header = (file[at + 1] & 1) != 0 ? 7 : 9;
      int length = ((file[at + 3] & 3) << 11) | ((file[at + 4] & 0xFF) << 3) | ((file[at + 5] & 0xFF) >> 5);
      if (asc.size() == 0) {
        int object = ((file[at + 2] & 0xFF) >> 6) + 1;
        int rate = ((file[at + 2] & 0xFF) >> 2) & 15;
        int channels = ((file[at + 2] & 1) << 2) | ((file[at + 3] & 0xFF) >> 6);
        asc.write((object << 3) | (rate >> 1));
        asc.write(((rate & 1) << 7) | (channels << 3));
      }
      byte[] frame = new byte[length - header];
      System.arraycopy(file, at + header, frame, 0, frame.length);
      frames.add(frame);
      at += length;
    }
    return frames;
  }

  /** The access units of an Annex B stream (one per delimiter), without the SPS and PPS. */
  static List<byte[]> accessUnits(byte[] s, ByteArrayOutputStream sps, ByteArrayOutputStream pps) {
    List<Integer> starts = new ArrayList<>();
    for (int i = 0; i + 3 <= s.length; i++) {
      if (s[i] == 0 && s[i + 1] == 0 && s[i + 2] == 1) {
        starts.add(i > 0 && s[i - 1] == 0 ? i - 1 : i);
        i += 2;
      }
    }
    List<byte[]> units = new ArrayList<>();
    ByteArrayOutputStream unit = null;
    for (int k = 0; k < starts.size(); k++) {
      int from = starts.get(k);
      int to = k + 1 < starts.size() ? starts.get(k + 1) : s.length;
      int type = s[from + (s[from + 2] == 1 ? 3 : 4)] & 0x1F;
      ByteArrayOutputStream target;
      if (type == 7) {
        target = sps;
      } else if (type == 8) {
        target = pps;
      } else if (type == 9) {
        if (unit != null) units.add(unit.toByteArray());
        unit = new ByteArrayOutputStream();
        continue;
      } else {
        target = unit;
      }
      if (target != null) target.write(s, from, to - from);
    }
    if (unit != null) units.add(unit.toByteArray());
    return units;
  }

  // --- Synchronous decoding -------------------------------------------------------------------

  /** What came out of a codec: formats, buffers and the bytes of the first one. */
  static final class Output {
    final List<String> formats = new ArrayList<>();
    int buffers;
    long bytes;
    long firstPts = -1;
    long lastPts = -1;
    boolean endOfStream;
    byte[] first;
    int buffersChanged;
    ByteArrayOutputStream pcm = new ByteArrayOutputStream();
  }

  static String describe(MediaFormat f) {
    if (f.getString("mime").startsWith("audio/")) {
      return f.getString("mime") + " " + f.getInteger("sample-rate") + " Hz " + f.getInteger("channel-count") + " canal(aux)"
          + " pcm-encoding " + f.getInteger("pcm-encoding");
    }
    return f.getString("mime") + " " + f.getInteger("width") + "x" + f.getInteger("height") + " stride " + f.getInteger("stride")
        + " slice-height " + f.getInteger("slice-height") + " color-format " + f.getInteger("color-format");
  }

  static void take(Output out, ByteBuffer b, MediaCodec.BufferInfo info, boolean keepAll) {
    if (info.size > 0) {
      byte[] data = new byte[info.size];
      b.position(info.offset);
      b.get(data);
      if (out.first == null) out.first = data;
      if (keepAll) out.pcm.write(data, 0, data.length);
      out.buffers++;
      out.bytes += info.size;
      if (out.firstPts < 0) out.firstPts = info.presentationTimeUs;
      out.lastPts = info.presentationTimeUs;
    }
    if ((info.flags & FLAG_END_OF_STREAM) != 0) out.endOfStream = true;
  }

  /**
   * The classic loop of the documentation: input buffers dequeued and filled, output buffers
   * dequeued until the end of the stream. `legacy`: the buffer arrays of getInputBuffers and
   * getOutputBuffers (refreshed on INFO_OUTPUT_BUFFERS_CHANGED) instead of getInputBuffer(index).
   */
  static Output decode(MediaCodec codec, List<byte[]> units, long step, boolean legacy, boolean keepAll, byte[] config) {
    Output out = new Output();
    codec.start();
    if (config != null) {
      // The codec specific data as the first input buffer, flagged BUFFER_FLAG_CODEC_CONFIG.
      int index = codec.dequeueInputBuffer(0);
      (legacy ? codec.getInputBuffers()[index] : codec.getInputBuffer(index)).put(config);
      codec.queueInputBuffer(index, 0, config.length, 0, FLAG_CODEC_CONFIG);
    }
    ByteBuffer[] inputs = legacy ? codec.getInputBuffers() : null;
    ByteBuffer[] outputs = legacy ? codec.getOutputBuffers() : null;
    MediaCodec.BufferInfo info = new MediaCodec.BufferInfo();
    int next = 0;
    boolean inputDone = false;
    for (int round = 0; round < 10000 && !out.endOfStream; round++) {
      if (!inputDone) {
        int index = codec.dequeueInputBuffer(10000);
        if (index >= 0) {
          ByteBuffer in = legacy ? inputs[index] : codec.getInputBuffer(index);
          in.clear();
          if (next < units.size()) {
            in.put(units.get(next));
            codec.queueInputBuffer(index, 0, units.get(next).length, next * step, 0);
            next++;
          } else {
            codec.queueInputBuffer(index, 0, 0, 0, FLAG_END_OF_STREAM);
            inputDone = true;
          }
        }
      }
      int index = codec.dequeueOutputBuffer(info, 10000);
      if (index == OUTPUT_FORMAT_CHANGED) {
        out.formats.add(describe(codec.getOutputFormat()));
      } else if (index == OUTPUT_BUFFERS_CHANGED) {
        out.buffersChanged++;
        if (legacy) outputs = codec.getOutputBuffers();
      } else if (index >= 0) {
        take(out, legacy ? outputs[index] : codec.getOutputBuffer(index), info, keepAll);
        codec.releaseOutputBuffer(index, false);
      }
    }
    codec.stop();
    return out;
  }

  /** The picture an Image shows, as I420 whatever the layout of its planes. */
  static byte[] i420(Image image) {
    ByteArrayOutputStream out = new ByteArrayOutputStream();
    Image.Plane[] planes = image.getPlanes();
    for (int p = 0; p < planes.length; p++) {
      ByteBuffer b = planes[p].getBuffer();
      int width = p == 0 ? image.getWidth() : image.getWidth() / 2, height = p == 0 ? image.getHeight() : image.getHeight() / 2;
      for (int y = 0; y < height; y++) {
        for (int x = 0; x < width; x++) out.write(b.get(y * planes[p].getRowStride() + x * planes[p].getPixelStride()));
      }
    }
    return out.toByteArray();
  }

  /** Decodes up to the first output buffer with something in it and describes its getOutputImage. */
  static String firstImage(MediaCodec codec, MediaFormat format, List<byte[]> units, long step) {
    codec.configure(format, null, null, 0);
    codec.start();
    MediaCodec.BufferInfo info = new MediaCodec.BufferInfo();
    String result = "rien";
    for (int round = 0, next = 0; round < 1000; round++) {
      int in = codec.dequeueInputBuffer(10000);
      if (in >= 0) {
        if (next == 0) result = "entrée " + codec.getInputImage(in);
        byte[] unit = next < units.size() ? units.get(next) : new byte[0];
        codec.getInputBuffer(in).put(unit);
        codec.queueInputBuffer(in, 0, unit.length, next * step, next < units.size() ? 0 : FLAG_END_OF_STREAM);
        next++;
      }
      int index = codec.dequeueOutputBuffer(info, 10000);
      if (index < 0 || info.size == 0) continue;
      Image image = codec.getOutputImage(index);
      if (image == null) {
        result += ", sortie null";
      } else {
        StringBuilder planes = new StringBuilder();
        for (Image.Plane p : image.getPlanes()) {
          planes.append(" [").append(p.getPixelStride()).append('/').append(p.getRowStride()).append(", ").append(p.getBuffer().remaining())
              .append(p.getBuffer().isReadOnly() ? ", lecture seule]" : "]");
        }
        result += ", sortie " + image.getWidth() + "x" + image.getHeight() + " format 0x" + Integer.toHexString(image.getFormat()) + " heure "
            + image.getTimestamp() + " cadre " + image.getCropRect() + planes + ", CRC-32 en I420 " + crc(i420(image));
      }
      codec.releaseOutputBuffer(index, false);
      if (image != null) result += ", une fois rendue : " + thrown(() -> image.getWidth());
      result += ", tampon rendu : " + thrown(() -> codec.getOutputImage(index));
      break;
    }
    codec.stop();
    codec.release();
    return result;
  }

  static String crc(byte[] data) {
    CRC32 crc = new CRC32();
    crc.update(data, 0, data.length);
    return String.format("%08x", crc.getValue());
  }

  /**
   * The tone's frequency (rising zero crossings of 16-bit PCM), to the nearest 10 Hz, away from both
   * ends: 2048 and 1024 samples, fewer below 44100 Hz.
   */
  static long tone(byte[] pcm, int rate) {
    int samples = pcm.length / 2;
    int start = 2048 * Math.min(rate, 44100) / 44100;
    int first = -1, last = -1, crossings = 0;
    short previous = 0;
    for (int i = start; i < samples - start / 2; i++) {
      short s = (short) ((pcm[2 * i] & 0xFF) | (pcm[2 * i + 1] << 8));
      if (i > start && previous < 0 && s >= 0) {
        if (first < 0) first = i;
        last = i;
        crossings++;
      }
      previous = s;
    }
    if (crossings < 2) return 0;
    return Math.round((crossings - 1) * (double) rate / (last - first) / 10) * 10;
  }

  static MediaFormat aacFormat(byte[] asc) {
    MediaFormat format = MediaFormat.createAudioFormat("audio/mp4a-latm", 44100, 1);
    format.setByteBuffer("csd-0", ByteBuffer.wrap(asc));
    return format;
  }

  static MediaFormat avcFormat(byte[] sps, byte[] pps) {
    MediaFormat format = MediaFormat.createVideoFormat("video/avc", 80, 60);
    format.setByteBuffer("csd-0", ByteBuffer.wrap(sps));
    format.setByteBuffer("csd-1", ByteBuffer.wrap(pps));
    return format;
  }

  // --- Asynchronous decoding (setCallback) -----------------------------------------------------

  static Output decodeAsync(MediaCodec codec, MediaFormat format, List<byte[]> units, long step) throws Exception {
    Output out = new Output();
    CountDownLatch done = new CountDownLatch(1);
    HandlerThread thread = new HandlerThread("codec-callbacks");
    thread.start();
    int[] next = {0};
    codec.setCallback(new MediaCodec.Callback() {
      @Override
      public void onInputBufferAvailable(MediaCodec c, int index) {
        if (next[0] > units.size()) return;
        ByteBuffer in = c.getInputBuffer(index);
        if (next[0] < units.size()) {
          byte[] unit = units.get(next[0]);
          in.put(unit);
          c.queueInputBuffer(index, 0, unit.length, next[0] * step, 0);
        } else {
          c.queueInputBuffer(index, 0, 0, 0, FLAG_END_OF_STREAM);
        }
        next[0]++;
      }

      @Override
      public void onOutputBufferAvailable(MediaCodec c, int index, MediaCodec.BufferInfo info) {
        take(out, c.getOutputBuffer(index), info, false);
        c.releaseOutputBuffer(index, false);
        if (out.endOfStream) done.countDown();
      }

      @Override
      public void onError(MediaCodec c, MediaCodec.CodecException e) {
        out.formats.add("erreur " + e.getMessage());
        done.countDown();
      }

      @Override
      public void onOutputFormatChanged(MediaCodec c, MediaFormat f) {
        out.formats.add(describe(f));
      }
    }, new Handler(thread.getLooper()));
    try {
      codec.configure(format, null, null, 0);
      codec.start();
      if (!done.await(30, TimeUnit.SECONDS)) out.formats.add("délai dépassé");
      codec.stop();
    } finally {
      codec.release();
      thread.quitSafely();
    }
    return out;
  }

  /** Whether both Media Foundation decoders are there (MP3's, raw's and Vorbis's always are). */
  static boolean aacAndAvc(MediaCodecList list) {
    return list.findDecoderForFormat(MediaFormat.createAudioFormat("audio/mp4a-latm", 44100, 1)) != null
        && list.findDecoderForFormat(MediaFormat.createVideoFormat("video/avc", 80, 60)) != null;
  }

  public static void main(String[] args) throws Exception {
    // An application's main thread has its looper (ActivityThread.main): MediaCodec's
    // constructor takes it for its EventHandler.
    Looper.prepareMainLooper();
    MediaCodecList list = new MediaCodecList(ALL_CODECS);
    MediaCodecInfo[] infos = list.getCodecInfos();
    if (!aacAndAvc(list)) {
      // A Windows without Media Foundation (Windows Server without its feature, N editions):
      // a device without these codecs. The e2e test is skipped (SKIP_REGULAR_EXPRESSION).
      System.out.println("[SKIP] Media Foundation absente ou sans décodeur AAC ou H.264");
      return;
    }
    check("liste des codecs", () -> {
      StringBuilder b = new StringBuilder();
      for (MediaCodecInfo info : infos) {
        if (info.getName().equals("c2.android.hevc.encoder")) continue; // Windows' HEVC extension: not everywhere
        if (b.length() > 0) b.append(", ");
        b.append(info.getName()).append(" (").append(String.join(",", info.getSupportedTypes())).append(info.isEncoder() ? ", encodeur" : ", décodeur")
            .append(info.isSoftwareOnly() ? ", logiciel)" : ")");
      }
      return b;
    });
    check("findDecoderForFormat", () -> {
      MediaFormat big = MediaFormat.createVideoFormat("video/avc", 8192, 8192);
      MediaFormat mono = MediaFormat.createAudioFormat("audio/mp4a-latm", 44100, 1);
      MediaFormat odd = MediaFormat.createAudioFormat("audio/mp4a-latm", 44000, 1);
      return "AAC 44100 Hz mono → " + list.findDecoderForFormat(mono) + ", H.264 80x60 → "
          + list.findDecoderForFormat(MediaFormat.createVideoFormat("video/avc", 80, 60)) + ", H.264 8192x8192 → "
          + list.findDecoderForFormat(big) + ", AAC 44000 Hz → " + list.findDecoderForFormat(odd) + ", MP3 → "
          + list.findDecoderForFormat(MediaFormat.createAudioFormat("audio/mpeg", 44100, 2)) + ", Vorbis → "
          + list.findDecoderForFormat(MediaFormat.createAudioFormat("audio/vorbis", 48000, 2)) + ", PCM → "
          + list.findDecoderForFormat(MediaFormat.createAudioFormat("audio/raw", 8000, 1));
    });
    check("couleurs de c2.android.avc.decoder", () -> {
      MediaCodec codec = MediaCodec.createByCodecName("c2.android.avc.decoder");
      int[] colors = codec.getCodecInfo().getCapabilitiesForType("video/avc").colorFormats;
      codec.release();
      StringBuilder b = new StringBuilder();
      for (int c : colors) b.append(b.length() > 0 ? ", " : "").append(Integer.toHexString(c));
      return b;
    });
    check("createByCodecName(OMX.google.aac.decoder)", () -> {
      MediaCodec codec = MediaCodec.createByCodecName("OMX.google.aac.decoder");
      String s = "nom " + codec.getName() + ", canonique " + codec.getCanonicalName() + ", info " + codec.getCodecInfo().getName();
      codec.release();
      return s;
    });
    check("createDecoderByType(audio/mpeg)", () -> {
      MediaCodec codec = MediaCodec.createDecoderByType("audio/mpeg");
      try {
        return codec.getName();
      } finally {
        codec.release();
      }
    });
    check("createDecoderByType(audio/ac3)", () -> MediaCodec.createDecoderByType("audio/ac3"));
    check("dequeueInputBuffer avant start", () -> {
      MediaCodec codec = MediaCodec.createDecoderByType("audio/mp4a-latm");
      try {
        return codec.dequeueInputBuffer(0);
      } finally {
        codec.release();
      }
    });

    ByteArrayOutputStream asc = new ByteArrayOutputStream();
    List<byte[]> frames = adtsFrames(sample(AAC), asc);
    check("AAC (getInputBuffer)", () -> {
      MediaCodec codec = MediaCodec.createDecoderByType("audio/mp4a-latm");
      codec.configure(aacFormat(asc.toByteArray()), null, null, 0);
      Output out = decode(codec, frames, 1024L * 1000000 / 44100, false, true, null);
      codec.release();
      return frames.size() + " trames → " + out.formats + ", " + out.buffers + " tampons, " + out.bytes / 2 + " échantillons, pts "
          + out.firstPts + ".." + out.lastPts + ", fin " + out.endOfStream + ", tonalité " + tone(out.pcm.toByteArray(), 44100) + " Hz";
    });
    check("AAC (codec config en tampon, getInputBuffers)", () -> {
      MediaCodec codec = MediaCodec.createDecoderByType("audio/mp4a-latm");
      codec.configure(MediaFormat.createAudioFormat("audio/mp4a-latm", 44100, 1), null, null, 0);
      Output out = decode(codec, frames, 1024L * 1000000 / 44100, true, false, asc.toByteArray());
      codec.release();
      return out.formats + ", " + out.buffers + " tampons, " + out.bytes / 2 + " échantillons, fin " + out.endOfStream;
    });

    ByteArrayOutputStream sps = new ByteArrayOutputStream();
    ByteArrayOutputStream pps = new ByteArrayOutputStream();
    List<byte[]> units = accessUnits(sample(H264), sps, pps);
    check("H.264 (getOutputBuffer)", () -> {
      MediaCodec codec = MediaCodec.createDecoderByType("video/avc");
      codec.configure(avcFormat(sps.toByteArray(), pps.toByteArray()), null, null, 0);
      Output out = decode(codec, units, 100000, false, false, null);
      codec.release();
      return units.size() + " unités → " + out.formats + ", " + out.buffers + " images de " + (out.buffers > 0 ? out.bytes / out.buffers : 0)
          + " octets, pts " + out.firstPts + ".." + out.lastPts + ", fin " + out.endOfStream + ", CRC-32 de la première " + crc(out.first);
    });
    check("H.264 NV12 (getOutputBuffers)", () -> {
      MediaCodec codec = MediaCodec.createDecoderByType("video/avc");
      MediaFormat format = avcFormat(sps.toByteArray(), pps.toByteArray());
      format.setInteger("color-format", COLOR_FORMAT_YUV420_SEMIPLANAR);
      codec.configure(format, null, null, 0);
      Output out = decode(codec, units, 100000, true, false, null);
      codec.release();
      byte[] luma = java.util.Arrays.copyOf(out.first, 80 * 60);
      return out.formats + ", " + out.buffers + " images, CRC-32 de la luminance de la première " + crc(luma);
    });
    check("H.264 (getOutputImage)", () -> firstImage(MediaCodec.createDecoderByType("video/avc"),
        avcFormat(sps.toByteArray(), pps.toByteArray()), units, 100000));
    check("H.264 NV12 (getOutputImage)", () -> {
      MediaFormat format = avcFormat(sps.toByteArray(), pps.toByteArray());
      format.setInteger("color-format", COLOR_FORMAT_YUV420_SEMIPLANAR);
      return firstImage(MediaCodec.createDecoderByType("video/avc"), format, units, 100000);
    });
    check("AAC (getOutputImage)", () -> firstImage(MediaCodec.createDecoderByType("audio/mp4a-latm"), aacFormat(asc.toByteArray()),
        frames, 1024L * 1000000 / 44100));
    check("H.264 asynchrone (setCallback)", () -> {
      Output out = decodeAsync(MediaCodec.createDecoderByType("video/avc"), avcFormat(sps.toByteArray(), pps.toByteArray()), units, 100000);
      return out.formats + ", " + out.buffers + " images, pts " + out.firstPts + ".." + out.lastPts + ", fin " + out.endOfStream
          + ", CRC-32 de la première " + crc(out.first);
    });
    check("après une erreur de décodage", () -> {
      // A raw AAC frame whose AudioSpecificConfig was never given.
      MediaCodec codec = MediaCodec.createDecoderByType("audio/mp4a-latm");
      MediaFormat format = MediaFormat.createAudioFormat("audio/mp4a-latm", 44100, 1);
      codec.configure(format, null, null, 0);
      codec.start();
      int index = codec.dequeueInputBuffer(0), other = codec.dequeueInputBuffer(0);
      codec.getInputBuffer(index).put(frames.get(0));
      codec.queueInputBuffer(index, 0, frames.get(0).length, 0, 0);
      String s = "dequeueOutputBuffer " + thrown(() -> codec.dequeueOutputBuffer(new MediaCodec.BufferInfo(), 0))
          + ", queueInputBuffer " + thrown(() -> { codec.queueInputBuffer(other, 0, 0, 0, 0); return null; })
          + ", getOutputFormat " + thrown(codec::getOutputFormat) + ", flush " + thrown(() -> { codec.flush(); return null; });
      codec.stop();
      codec.configure(format, null, null, 0);
      s += " ; après stop et configure : getOutputFormat " + thrown(() -> describe(codec.getOutputFormat()));
      codec.release();
      return s;
    });
    check("setCallback pour une seule exécution", () -> {
      HandlerThread thread = new HandlerThread("codec-callbacks");
      thread.start();
      MediaCodec codec = MediaCodec.createDecoderByType("audio/mp4a-latm");
      MediaCodec.Callback nothing = new MediaCodec.Callback() {
        @Override
        public void onInputBufferAvailable(MediaCodec c, int index) {}

        @Override
        public void onOutputBufferAvailable(MediaCodec c, int index, MediaCodec.BufferInfo info) {}

        @Override
        public void onError(MediaCodec c, MediaCodec.CodecException e) {}

        @Override
        public void onOutputFormatChanged(MediaCodec c, MediaFormat f) {}
      };
      codec.setCallback(nothing, new Handler(thread.getLooper()));
      codec.configure(aacFormat(asc.toByteArray()), null, null, 0);
      codec.start();
      String s = "en marche : dequeueInputBuffer " + thrown(() -> codec.dequeueInputBuffer(0)) + ", getInputBuffers "
          + thrown(codec::getInputBuffers) + ", setCallback " + thrown(() -> { codec.setCallback(nothing, new Handler(thread.getLooper())); return null; });
      codec.stop();
      codec.configure(aacFormat(asc.toByteArray()), null, null, 0);
      codec.start();
      s += " ; après stop, configure et start : dequeueInputBuffer " + thrown(() -> codec.dequeueInputBuffer(0));
      codec.release();
      thread.quitSafely();
      return s;
    });
    check("AAC asynchrone (setCallback)", () -> {
      Output out = decodeAsync(MediaCodec.createDecoderByType("audio/mp4a-latm"), aacFormat(asc.toByteArray()), frames, 1024L * 1000000 / 44100);
      return out.formats + ", " + out.buffers + " tampons, " + out.bytes / 2 + " échantillons, fin " + out.endOfStream;
    });
  }
}
