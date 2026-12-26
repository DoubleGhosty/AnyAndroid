package aa.host;

import android.media.MediaCodecList;
import android.media.MediaExtractor;
import android.media.MediaPlayer;
import android.os.Looper;
import java.io.ByteArrayOutputStream;
import java.io.FileOutputStream;
import java.nio.ByteBuffer;
import java.nio.charset.StandardCharsets;
import java.util.ArrayList;
import java.util.Arrays;
import java.util.List;

/**
 * Self-test of what MPEG4Extractor does beyond a plain file (e2e host-media-gapless,
 * process-media-player-mp4): the encoder's silence an edit list or iTunes' comment gives, taken off by
 * MediaCodec and MediaPlayer, and fragments (e2e host-media-fragments). The files are those of tests/e2e/data/media pushed to /data/local/tmp
 * (how they were made and what is known of them: tests/unit/test_media_gapless.cpp and
 * test_media_fragments.cpp), and what this
 * probe makes of them.
 */
public final class Mp4Probe {
  private Mp4Probe() {}

  static final String DELAY = "sine440-delay.m4a";
  /** The same with a mdhd that counts the encoder's last 478 samples, and with iTunSMPB instead of the elst. */
  static final String WHOLE = "sine440-whole.m4a";
  static final String ITUNES = "sine440-itunes.m4a";

  static final String FRAGMENTS = "sine440-frag-sidx.m4a";
  static final String CUT = "sine440-frag-cut.m4a";
  static final String BOTH = "testsrc2-sine440-frag.mp4";

  static int find(byte[] file, String type) {
    byte[] t = type.getBytes(StandardCharsets.ISO_8859_1);
    for (int i = 4; i + 4 <= file.length; i++) {
      if (file[i] == t[0] && file[i + 1] == t[1] && file[i + 2] == t[2] && file[i + 3] == t[3]) return i - 4;
    }
    throw new IllegalArgumentException(type);
  }

  static byte[] box(String type, byte[]... parts) {
    ByteArrayOutputStream out = new ByteArrayOutputStream();
    int size = 8;
    for (byte[] p : parts) size += p.length;
    byte[] head = ByteBuffer.allocate(8).putInt(size).put(type.getBytes(StandardCharsets.ISO_8859_1)).array();
    out.write(head, 0, 8);
    for (byte[] p : parts) out.write(p, 0, p.length);
    return out.toByteArray();
  }

  static void write(String name, byte[] bytes) throws Exception {
    try (FileOutputStream out = new FileOutputStream(Mp3Probe.DIRECTORY + name)) {
      out.write(bytes);
    }
  }

  static void writeGapless() throws Exception {
    byte[] file = MediaExtractorProbe.readAll(Mp3Probe.DIRECTORY + DELAY);
    byte[] whole = file.clone();
    ByteBuffer.wrap(whole).putInt(find(file, "mdhd") + 24, 23552);
    write(WHOLE, whole);

    // The comment at the end of the ilst, itself the end of the file and of the boxes around it.
    byte[] comment = box("----", box("mean", new byte[4], "com.apple.iTunes".getBytes()), box("name", new byte[4], "iTunSMPB".getBytes()),
        box("data", new byte[] {0, 0, 0, 1, 0, 0, 0, 0}, " 00000000 00000400 000001DE 0000000000005622 00000000".getBytes()));
    ByteBuffer itunes = ByteBuffer.allocate(file.length + comment.length).put(file).put(comment);
    for (String type : new String[] {"moov", "udta", "meta", "ilst"}) {
      int at = find(file, type);
      itunes.putInt(at, itunes.getInt(at) + comment.length);
    }
    itunes.position(find(file, "edts") + 4);
    itunes.put("free".getBytes());
    write(ITUNES, itunes.array());
  }

  /** Where seekTo leads in the three modes: the time of the sample and its size. */
  static String seek(MediaExtractor x, long time) {
    List<String> found = new ArrayList<>();
    for (int mode = 0; mode < 3; mode++) {
      x.seekTo(time, mode);
      found.add(x.getSampleSize() < 0 ? "fin" : x.getSampleTime() + " (" + x.getSampleSize() + " o)");
    }
    return time + " → " + String.join(", ", found);
  }

  static void extract(String file, long... times) {
    MediaCodecProbe.check(file, () -> {
      MediaExtractor x = Mp3Probe.open(file);
      String s = x.getTrackCount() + " piste : " + MediaExtractorProbe.describe(x.getTrackFormat(0)) + " ; " + MediaExtractorProbe.samples(x, 1);
      x.release();
      return s;
    });
    MediaCodecProbe.check(file + ", seekTo", () -> {
      MediaExtractor x = Mp3Probe.open(file);
      List<String> s = new ArrayList<>();
      for (long time : times) s.add(seek(x, time));
      x.release();
      return String.join(" ; ", s);
    });
  }

  static int peak(byte[] pcm, int from, int count) {
    int peak = 0;
    for (int i = from; i < from + count; i++) peak = Math.max(peak, Math.abs((pcm[2 * i] & 0xFF) | pcm[2 * i + 1] << 8));
    return peak;
  }

  /** The sound of a file, and whether a sine of 4096 fills its first and last periods. */
  static String decode(String file, long from) throws Exception {
    byte[][] sound = new byte[1][];
    String s = Mp3Probe.decode(file, null, from, sound);
    int samples = sound[0].length / 2;
    return s + ", première période pleine " + (peak(sound[0], 0, 101) > 3000) + ", dernière " + (peak(sound[0], samples - 101, 101) > 3000);
  }

  static void gapless() throws Exception {
    writeGapless();
    for (String file : new String[] {DELAY, WHOLE, ITUNES}) extract(file, 250000, 0, 5000000);
    for (String file : new String[] {DELAY, WHOLE, ITUNES}) MediaCodecProbe.check(file + " → MediaCodec", () -> decode(file, 0));
    MediaCodecProbe.check(DELAY + " → MediaCodec, dès 250 ms", () -> decode(DELAY, 250000));
  }

  /** The file of fragments, and its first 3700 bytes in CUT: 16 frames of 23. */
  static byte[] writeCut() throws Exception {
    byte[] whole = MediaExtractorProbe.readAll(Mp3Probe.DIRECTORY + FRAGMENTS);
    write(CUT, Arrays.copyOf(whole, 3700));
    return whole;
  }

  /**
   * Fragments (moof): a sound with a sidx, cut in the middle of its fourth fragment too, and pictures
   * with a sound without one.
   */
  static void fragments() throws Exception {
    byte[] whole = writeCut();
    extract(FRAGMENTS, 250000, 300000, 0, 116099, 5000000);
    MediaCodecProbe.check(BOTH, () -> {
      MediaExtractor x = Mp3Probe.open(BOTH);
      x.selectTrack(1);
      String s = MediaExtractorProbe.describe(x.getTrackFormat(0)) + " | " + MediaExtractorProbe.describe(x.getTrackFormat(1)) + " ; "
          + MediaExtractorProbe.samples(x, 2) + " ; seekTo " + seek(x, 250000);
      x.release();
      return s;
    });
    MediaCodecProbe.check(CUT, () -> {
      MediaExtractor x = Mp3Probe.open(CUT);
      int[] samples = {1};
      String end = MediaCodecProbe.thrown(() -> {
        while (x.advance()) samples[0]++;
        return "fin";
      });
      return samples[0] + " échantillons, advance " + end + ", readSampleData "
          + MediaCodecProbe.thrown(() -> x.readSampleData(ByteBuffer.allocate(1 << 16), 0));
    });
    MediaCodecProbe.check("sidx cassé, fragment cassé", () -> {
      byte[] b = whole.clone();
      ByteBuffer.wrap(b).putInt(find(b, "sidx") + 16, 0);
      String s = Mp3Probe.refused(b);
      MediaExtractor x = new MediaExtractor();
      b = whole.clone();
      b[find(b, "tfhd") + 8] = 1;
      x.setDataSource(new MediaExtractorProbe.Bytes(b));
      return s + ", " + MediaCodecProbe.thrown(() -> {
        x.selectTrack(0);
        return "choisie";
      });
    });
    MediaCodecProbe.check(FRAGMENTS + " → MediaCodec", () -> decode(FRAGMENTS, 0));
    MediaCodecProbe.check(FRAGMENTS + " → MediaCodec, dès 250 ms", () -> decode(FRAGMENTS, 250000));
    for (int track : new int[] {0, 1}) {
      MediaCodecProbe.check(BOTH + " piste " + track + " → MediaCodec", () -> MediaExtractorProbe.decodeTrack(Mp3Probe.DIRECTORY + BOTH, track));
    }
  }

  /** MediaPlayer to the end of a file: its duration, the position it stops at, and one it is sent to. */
  static void play(String file) {
    MediaExtractorProbe.play(Mp3Probe.DIRECTORY + file);
    MediaCodecProbe.check("MediaPlayer " + file + ", position", () -> {
      MediaPlayer player = new MediaPlayer();
      try {
        player.setDataSource(Mp3Probe.DIRECTORY + file);
        player.prepare();
        int before = player.getCurrentPosition();
        player.start();
        long until = System.currentTimeMillis() + 5000;
        while (player.isPlaying() && System.currentTimeMillis() < until) Thread.sleep(20);
        return before + " ms puis " + player.getCurrentPosition() + " ms sur " + player.getDuration();
      } finally {
        player.release();
      }
    });
  }

  static boolean skipped() {
    if (MediaCodecProbe.aacAndAvc(new MediaCodecList(MediaExtractorProbe.ALL_CODECS))) return false;
    System.out.println("[SKIP] Media Foundation absente ou sans décodeur AAC ou H.264");
    return true;
  }

  /** In an application's process, once its activity is in the foreground (ProcessLauncher --probe). */
  public static Object run(Object application) throws Exception {
    if (skipped()) return null;
    writeGapless();
    writeCut();
    for (String file : new String[] {DELAY, WHOLE, ITUNES, FRAGMENTS, CUT}) play(file);
    MediaExtractorProbe.play(Mp3Probe.DIRECTORY + BOTH);
    return null;
  }

  public static void main(String[] args) throws Exception {
    // MediaCodec's constructor takes the thread's looper for its EventHandler.
    Looper.prepareMainLooper();
    if (skipped()) return;
    if (args.length > 0 && args[0].equals("fragments")) fragments();
    else gapless();
  }
}
