package aa.host;

import android.media.MediaCodec;
import android.media.MediaCodecList;
import android.media.MediaDataSource;
import android.media.MediaExtractor;
import android.media.MediaFormat;
import android.media.MediaPlayer;
import android.os.Looper;
import java.io.ByteArrayOutputStream;
import java.io.FileInputStream;
import java.nio.ByteBuffer;
import java.util.ArrayList;
import java.util.List;
import java.util.TreeSet;
import java.util.zip.CRC32;

/**
 * Self-test of MediaExtractor (e2e host-media-extractor and host-media-extractor-decode): the
 * real MediaExtractor and MediaFormat of Android 17 over the bridge's MP4 and ADTS extractors (MP3: Mp3Probe), on
 * the files of tests/e2e/data/media in /data/local/tmp (the MP4 pushed there, the others written
 * from the bytes this probe and MediaCodecProbe hold; see
 * tests/unit/test_media_extractor.cpp): testsrc2-sine440.mp4 (H.264 80x60, five pictures, and AAC
 * LC mono 44.1 kHz, ten frames; moov at the end), sine440-mono-44k.m4a (the AAC alone, moov
 * first) and sine440-mono-44k.aac (ADTS). With the argument "decode", the tracks go to
 * MediaCodec as an application plays them: the first picture's CRC-32 is FFmpeg's (that of
 * host-media-codec); in an application's process (run), MediaPlayer plays the AAC files.
 * Without Media Foundation, the decoding parts say so on one line beginning with "[SKIP]".
 */
public final class MediaExtractorProbe {
  private MediaExtractorProbe() {}

  // The framework's constants (not copied from the stubs, which declare no constant values).
  static final int SEEK_TO_PREVIOUS_SYNC = 0;
  static final int SEEK_TO_NEXT_SYNC = 1;
  static final int SEEK_TO_CLOSEST_SYNC = 2;
  static final int TYPE_INTEGER = 1;
  static final int TYPE_LONG = 2;
  static final int TYPE_STRING = 4;
  static final int TYPE_BYTE_BUFFER = 5;
  static final int FLAG_END_OF_STREAM = 4;
  static final int TRY_AGAIN_LATER = -1;
  static final int ALL_CODECS = 1;

  static final String MP4 = "/data/local/tmp/testsrc2-sine440.mp4";
  /** The same samples in Matroska (see MatroskaProbe). */
  static final String MKV = "/data/local/tmp/testsrc2-sine440.mkv";
  static final String M4A = "/data/local/tmp/sine440-mono-44k.m4a";
  static final String ADTS = "/data/local/tmp/sine440-mono-44k.aac";
  static final String H264 = "/data/local/tmp/testsrc2-80x60.h264";

  /** tests/e2e/data/media/sine440-mono-44k.m4a. */
  static final String M4A_BYTES =
      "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"
      + "4X8zvuf4N7w5Mzuh/4T78A==";

  /** The files besides the pushed MP4 (one --push per run): from the bytes the probes hold. */
  static void writeSamples() throws Exception {
    String[][] files = {{M4A, M4A_BYTES}, {ADTS, MediaCodecProbe.AAC}, {H264, MediaCodecProbe.H264}};
    for (String[] f : files) {
      try (java.io.FileOutputStream out = new java.io.FileOutputStream(f[0])) {
        out.write(MediaCodecProbe.sample(f[1]));
      }
    }
  }

  /** In hexadecimal, or for more than 64 bytes (Vorbis's codebooks) their number and CRC-32. */
  static String hex(ByteBuffer b) {
    ByteBuffer d = b.duplicate();
    if (d.remaining() > 64) {
      byte[] all = new byte[d.remaining()];
      d.get(all);
      return "(" + all.length + " octets, CRC-32 " + crc(all, all.length) + ")";
    }
    StringBuilder s = new StringBuilder();
    while (d.hasRemaining()) s.append(String.format("%02x", d.get() & 0xFF));
    return s.toString();
  }

  /** Every key of a format, sorted, with its value (a buffer in hexadecimal). */
  static String describe(MediaFormat f) {
    StringBuilder b = new StringBuilder();
    for (String key : new TreeSet<>(f.getKeys())) {
      if (b.length() > 0) b.append(", ");
      b.append(key).append('=');
      int type = f.getValueTypeForKey(key);
      if (type == TYPE_INTEGER) b.append(f.getInteger(key));
      else if (type == TYPE_LONG) b.append(f.getLong(key)).append('L');
      else if (type == TYPE_STRING) b.append(f.getString(key));
      else if (type == TYPE_BYTE_BUFFER) b.append(hex(f.getByteBuffer(key)));
      else b.append("(type ").append(type).append(')');
    }
    return b.toString();
  }

  static String crc(byte[] data, int size) {
    CRC32 c = new CRC32();
    c.update(data, 0, size);
    return String.format("%08x", c.getValue());
  }

  /** The samples of the selected tracks: their order, per track times, flags and a CRC-32. */
  static String samples(MediaExtractor x, int tracks) {
    ByteBuffer buffer = ByteBuffer.allocateDirect(1 << 16);
    StringBuilder order = new StringBuilder();
    int[] count = new int[tracks];
    long[] first = new long[tracks];
    long[] last = new long[tracks];
    StringBuilder[] flags = new StringBuilder[tracks];
    CRC32[] crcs = new CRC32[tracks];
    for (int t = 0; t < tracks; t++) {
      flags[t] = new StringBuilder();
      crcs[t] = new CRC32();
    }
    String mismatch = "";
    while (true) {
      int n = x.readSampleData(buffer, 0);
      if (n < 0) break;
      int t = x.getSampleTrackIndex();
      if (x.getSampleSize() != n || buffer.position() != 0 || buffer.limit() != n) mismatch = " (tailles incohérentes)";
      byte[] data = new byte[n];
      buffer.get(data);
      crcs[t].update(data);
      if (count[t] == 0) first[t] = x.getSampleTime();
      last[t] = x.getSampleTime();
      flags[t].append(x.getSampleFlags());
      count[t]++;
      order.append(t);
      if (!x.advance()) break;
    }
    StringBuilder b = new StringBuilder("ordre ").append(order);
    for (int t = 0; t < tracks; t++) {
      if (count[t] == 0) continue;
      b.append(" ; piste ").append(t).append(" : ").append(count[t]).append(" échantillons, ").append(first[t]).append("..").append(last[t])
          .append(" µs, drapeaux ").append(flags[t]).append(", CRC-32 ").append(String.format("%08x", crcs[t].getValue()));
    }
    return b.append(mismatch).toString();
  }

  static byte[] readAll(String path) throws Exception {
    try (FileInputStream in = new FileInputStream(path)) {
      ByteArrayOutputStream out = new ByteArrayOutputStream();
      byte[] chunk = new byte[8192];
      for (int n; (n = in.read(chunk)) > 0;) out.write(chunk, 0, n);
      return out.toByteArray();
    }
  }

  static MediaExtractor open(String path) throws Exception {
    MediaExtractor x = new MediaExtractor();
    x.setDataSource(path);
    return x;
  }

  /** An application's MediaDataSource over bytes in memory. */
  static final class Bytes extends MediaDataSource {
    final byte[] data;
    boolean closed;

    Bytes(byte[] data) {
      this.data = data;
    }

    @Override
    public int readAt(long position, byte[] buffer, int offset, int size) {
      if (position >= data.length) return -1;
      int n = (int) Math.min(size, data.length - position);
      System.arraycopy(data, (int) position, buffer, offset, n);
      return n;
    }

    @Override
    public long getSize() {
      return data.length;
    }

    @Override
    public void close() {
      closed = true;
    }
  }

  static void extract() throws Exception {
    MediaCodecProbe.check("getTrackCount sans source", () -> new MediaExtractor().getTrackCount());
    MediaCodecProbe.check("MP4 (chemin) : pistes", () -> {
      MediaExtractor x = open(MP4);
      StringBuilder b = new StringBuilder().append(x.getTrackCount());
      for (int i = 0; i < x.getTrackCount(); i++) b.append(" | ").append(i).append(" : ").append(describe(x.getTrackFormat(i)));
      x.release();
      return b;
    });
    MediaCodecProbe.check("MP4 : les deux pistes", () -> {
      MediaExtractor x = open(MP4);
      x.selectTrack(0);
      x.selectTrack(1);
      String s = samples(x, 2);
      x.release();
      return s;
    });
    MediaCodecProbe.check("MP4 : après la fin", () -> {
      MediaExtractor x = open(MP4);
      x.selectTrack(0);
      while (x.advance()) {}
      String s = "readSampleData " + x.readSampleData(ByteBuffer.allocate(16), 0) + ", temps " + x.getSampleTime() + ", piste "
          + x.getSampleTrackIndex() + ", taille " + x.getSampleSize() + ", drapeaux " + x.getSampleFlags() + ", advance " + x.advance()
          + ", cache " + x.getCachedDuration() + " " + x.hasCacheReachedEndOfStream();
      x.release();
      return s;
    });
    MediaCodecProbe.check("MP4 : seekTo vidéo 250000", () -> {
      MediaExtractor x = open(MP4);
      x.selectTrack(0);
      StringBuilder b = new StringBuilder();
      for (int mode : new int[] {SEEK_TO_PREVIOUS_SYNC, SEEK_TO_NEXT_SYNC, SEEK_TO_CLOSEST_SYNC}) {
        x.seekTo(250000, mode);
        b.append(b.length() > 0 ? ", " : "").append("mode ").append(mode).append(" → ").append(x.getSampleTime());
      }
      x.release();
      return b;
    });
    MediaCodecProbe.check("MP4 : seekTo audio 100000", () -> {
      MediaExtractor x = open(MP4);
      x.selectTrack(1);
      StringBuilder b = new StringBuilder();
      for (int mode : new int[] {SEEK_TO_PREVIOUS_SYNC, SEEK_TO_NEXT_SYNC, SEEK_TO_CLOSEST_SYNC}) {
        x.seekTo(100000, mode);
        b.append(b.length() > 0 ? ", " : "").append("mode ").append(mode).append(" → ").append(x.getSampleTime());
      }
      x.seekTo(100000, SEEK_TO_NEXT_SYNC);
      x.advance();
      b.append(", puis advance → ").append(x.getSampleTime());
      x.release();
      return b;
    });
    MediaCodecProbe.check("seekTo(0, 3)", () -> {
      MediaExtractor x = open(MP4);
      try {
        x.seekTo(0, 3);
        return "accepté";
      } finally {
        x.release();
      }
    });
    MediaCodecProbe.check("M4A (FileDescriptor, fermé ensuite)", () -> {
      MediaExtractor x = new MediaExtractor();
      try (FileInputStream in = new FileInputStream(M4A)) {
        x.setDataSource(in.getFD());
      }
      String s = x.getTrackCount() + " piste : " + describe(x.getTrackFormat(0));
      x.selectTrack(0);
      s += " ; " + samples(x, 1);
      x.release();
      return s;
    });
    MediaCodecProbe.check("ADTS (FileDescriptor, dès la deuxième trame)", () -> {
      byte[] file = readAll(ADTS);
      int frame = ((file[3] & 3) << 11) | ((file[4] & 0xFF) << 3) | ((file[5] & 0xFF) >> 5);
      MediaExtractor x = new MediaExtractor();
      try (FileInputStream in = new FileInputStream(ADTS)) {
        x.setDataSource(in.getFD(), frame, file.length - frame);
      }
      String s = "décalage " + frame + " : " + describe(x.getTrackFormat(0));
      x.selectTrack(0);
      s += " ; " + samples(x, 1);
      x.seekTo(30000, SEEK_TO_NEXT_SYNC);
      s += " ; seekTo(30000, NEXT_SYNC) → " + x.getSampleTime();
      x.seekTo(5000000, SEEK_TO_PREVIOUS_SYNC);
      try {
        s += " ; après la dernière trame → " + x.getSampleTime();
      } catch (IllegalArgumentException e) {
        s += " ; après la dernière trame → IllegalArgumentException";
      }
      x.release();
      return s;
    });
    MediaCodecProbe.check("MP4 (MediaDataSource)", () -> {
      Bytes source = new Bytes(readAll(MP4));
      MediaExtractor x = new MediaExtractor();
      x.setDataSource(source);
      x.selectTrack(1);
      x.selectTrack(0);
      String s = x.getTrackCount() + " pistes ; " + samples(x, 2) + " ; métriques " + x.getMetrics() + " ; fermé avant release "
          + source.closed;
      x.release();
      return s + ", après " + source.closed;
    });
    MediaCodecProbe.check("readSampleData (tampon du tas, décalage 100)", () -> {
      MediaExtractor x = open(MP4);
      x.selectTrack(1);
      ByteBuffer heap = ByteBuffer.allocate(4096);
      int n = x.readSampleData(heap, 100);
      byte[] data = new byte[n];
      heap.get(data);
      String s = n + " octets, position " + heap.position() + ", limite " + heap.limit() + ", CRC-32 " + crc(data, n);
      try {
        x.readSampleData(ByteBuffer.allocate(16), 0);
        s += ", tampon trop petit accepté";
      } catch (IllegalArgumentException e) {
        s += ", tampon trop petit : IllegalArgumentException";
      }
      x.release();
      return s;
    });
    MediaCodecProbe.check("H.264 brut (setDataSource)", () -> open(H264));
    MediaCodecProbe.check("H.264 brut (MediaDataSource)", () -> {
      Bytes source = new Bytes(readAll(H264));
      MediaExtractor x = new MediaExtractor();
      try {
        x.setDataSource(source);
        return "acceptée";
      } catch (java.io.IOException e) {
        return e.getClass().getName() + ": " + e.getMessage() + ", source fermée " + source.closed;
      } finally {
        x.release();
      }
    });
    MediaCodecProbe.check("deuxième setDataSource", () -> {
      MediaExtractor x = open(MP4);
      try {
        x.setDataSource(M4A);
        return "acceptée";
      } finally {
        x.release();
      }
    });
    MediaCodecProbe.check("getTrackFormat(7)", () -> {
      MediaExtractor x = open(MP4);
      try {
        return x.getTrackFormat(7);
      } finally {
        x.release();
      }
    });
    MediaCodecProbe.check("selectTrack(9)", () -> {
      MediaExtractor x = open(MP4);
      try {
        x.selectTrack(9);
        return "acceptée";
      } finally {
        x.release();
      }
    });
    MediaCodecProbe.check("getTrackCount après release", () -> {
      MediaExtractor x = open(MP4);
      x.release();
      return x.getTrackCount();
    });
  }

  /** A track through MediaCodec as an application plays it: its outputs and their CRC-32. */
  static String decodeTrack(String path, int track) throws Exception {
    MediaExtractor x = open(path);
    MediaFormat format = x.getTrackFormat(track);
    x.selectTrack(track);
    MediaCodec codec = MediaCodec.createDecoderByType(format.getString("mime"));
    codec.configure(format, null, null, 0);
    codec.start();
    MediaCodec.BufferInfo info = new MediaCodec.BufferInfo();
    List<String> formats = new ArrayList<>();
    ByteArrayOutputStream pcm = new ByteArrayOutputStream();
    byte[] first = null;
    int outputs = 0;
    boolean inputDone = false;
    boolean outputDone = false;
    long lastPts = -1;
    while (!outputDone) {
      if (!inputDone) {
        int in = codec.dequeueInputBuffer(10000);
        if (in >= 0) {
          int n = x.readSampleData(codec.getInputBuffer(in), 0);
          if (n < 0) {
            codec.queueInputBuffer(in, 0, 0, 0, FLAG_END_OF_STREAM);
            inputDone = true;
          } else {
            codec.queueInputBuffer(in, 0, n, x.getSampleTime(), 0);
            x.advance();
          }
        }
      }
      int out = codec.dequeueOutputBuffer(info, 10000);
      if (out == MediaCodecProbe.OUTPUT_FORMAT_CHANGED) {
        formats.add(MediaCodecProbe.describe(codec.getOutputFormat()));
      } else if (out >= 0) {
        if (info.size > 0) {
          ByteBuffer b = codec.getOutputBuffer(out);
          byte[] data = new byte[info.size];
          b.position(info.offset);
          b.get(data);
          if (first == null) first = data;
          pcm.write(data, 0, data.length);
          outputs++;
          lastPts = info.presentationTimeUs;
        }
        codec.releaseOutputBuffer(out, false);
        if ((info.flags & FLAG_END_OF_STREAM) != 0) outputDone = true;
      }
    }
    codec.stop();
    codec.release();
    x.release();
    String s = formats + ", " + outputs + " sorties, dernier pts " + lastPts;
    if (format.getString("mime").startsWith("video/")) return s + ", CRC-32 de la première image " + crc(first, first.length);
    return s + ", " + pcm.size() / 2 + " échantillons, tonalité " + MediaCodecProbe.tone(pcm.toByteArray(), format.getInteger("sample-rate")) + " Hz";
  }

  static void decode() throws Exception {
    if (!MediaCodecProbe.aacAndAvc(new MediaCodecList(ALL_CODECS))) {
      System.out.println("[SKIP] Media Foundation absente ou sans décodeur AAC ou H.264");
      return;
    }
    MediaCodecProbe.check("MP4 piste 0 → MediaCodec", () -> decodeTrack(MP4, 0));
    MediaCodecProbe.check("MP4 piste 1 → MediaCodec", () -> decodeTrack(MP4, 1));
    MediaCodecProbe.check("Matroska piste 0 → MediaCodec", () -> decodeTrack(MKV, 0));
    MediaCodecProbe.check("Matroska piste 1 → MediaCodec", () -> decodeTrack(MKV, 1));
    MediaCodecProbe.check("ADTS → MediaCodec", () -> decodeTrack(ADTS, 0));
  }

  /**
   * MediaPlayer on the AAC files (e2e process-media-player-aac), in an application's process
   * once its activity is in the foreground (ProcessLauncher --probe): NuPlayer's extractor and
   * MediaCodec's AAC decoder behind it; each file is prepared, its duration read, and played to
   * its end.
   */
  public static Object run(Object application) throws Exception {
    writeSamples();
    if (!MediaCodecProbe.aacAndAvc(new MediaCodecList(ALL_CODECS))) {
      System.out.println("[SKIP] Media Foundation absente ou sans décodeur AAC ou H.264");
      return null;
    }
    for (String path : new String[] {M4A, ADTS, MP4, MKV}) {
      play(path);
    }
    return null;
  }

  /** A sound file played to its end by MediaPlayer: its duration and its tracks (type, language). */
  static void play(String path) {
    MediaCodecProbe.check("MediaPlayer " + path.substring(path.lastIndexOf('/') + 1), () -> {
      MediaPlayer player = new MediaPlayer();
      try {
        player.setDataSource(path);
        player.prepare();
        StringBuilder s = new StringBuilder("durée " + player.getDuration() + " ms, pistes");
        for (MediaPlayer.TrackInfo t : player.getTrackInfo()) s.append(' ').append(t.getTrackType()).append(' ').append(t.getLanguage()).append(',');
        player.start();
        boolean playing = player.isPlaying();
        long until = System.currentTimeMillis() + 5000;
        while (player.isPlaying() && System.currentTimeMillis() < until) Thread.sleep(20);
        return s + " en lecture après start " + playing + ", lue jusqu'au bout " + !player.isPlaying();
      } finally {
        player.release();
      }
    });
  }

  public static void main(String[] args) throws Exception {
    // MediaCodec's constructor takes the thread's looper for its EventHandler.
    Looper.prepareMainLooper();
    writeSamples();
    if (args.length > 0 && args[0].equals("decode")) {
      decode();
    } else {
      extract();
    }
  }
}
