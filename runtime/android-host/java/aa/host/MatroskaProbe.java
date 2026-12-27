package aa.host;

import android.media.MediaExtractor;
import android.os.Looper;
import java.util.ArrayList;
import java.util.Arrays;
import java.util.List;

/**
 * Self-test of Matroska and WebM (e2e host-media-matroska, process-media-player-matroska): MediaExtractor
 * on pictures (H.264, VP9, HEVC) and sounds (AAC, Opus, Vorbis, FLAC, MP3), broken files, the sounds
 * through MediaCodec, then MediaPlayer. H.264 and AAC are decoded in host-media-extractor-decode and
 * process-media-player-aac, which need Media Foundation. The files are those of tests/e2e/data/media
 * pushed to /data/local/tmp (how they were made and what is known of them:
 * tests/unit/test_media_mkv.cpp).
 */
public final class MatroskaProbe {
  private MatroskaProbe() {}

  static final String AVC = "testsrc2-sine440.mkv";
  static final String VP9 = "testsrc2-vp9-opus.webm";
  static final String HEVC = "testsrc2-hevc.mkv";
  static final String[] SOUNDS = {"sine440-opus.webm", "sine440-vorbis-live.webm", "sine440-flac.mka", "sine440-mp3.mka"};

  /** The formats of all tracks, their samples together, and where seekTo leads each of them alone. */
  static void extract(String file, long... times) {
    MediaCodecProbe.check(file, () -> {
      MediaExtractor x = MediaExtractorProbe.open(Mp3Probe.DIRECTORY + file);
      List<String> formats = new ArrayList<>();
      for (int i = 0; i < x.getTrackCount(); i++) {
        formats.add(MediaExtractorProbe.describe(x.getTrackFormat(i)));
        x.selectTrack(i);
      }
      String s = x.getTrackCount() + " piste(s) : " + String.join(" | ", formats) + " ; " + MediaExtractorProbe.samples(x, x.getTrackCount())
          + " ; métriques " + x.getMetrics();
      x.release();
      return s;
    });
    MediaCodecProbe.check(file + ", seekTo", () -> {
      List<String> s = new ArrayList<>();
      MediaExtractor all = MediaExtractorProbe.open(Mp3Probe.DIRECTORY + file);
      int tracks = all.getTrackCount();
      all.release();
      for (int i = 0; i < tracks; i++) {
        MediaExtractor x = MediaExtractorProbe.open(Mp3Probe.DIRECTORY + file);
        x.selectTrack(i);
        for (long time : times) s.add("piste " + i + ", " + Mp4Probe.seek(x, time));
        x.release();
      }
      return String.join(" ; ", s);
    });
  }

  /** What an extractor makes of a file whose bytes are given: its tracks, and the samples of the first. */
  static String tracks(byte[] file) throws Exception {
    MediaExtractor x = new MediaExtractor();
    try {
      x.setDataSource(new MediaExtractorProbe.Bytes(file));
      if (x.getTrackCount() == 0) return "aucune piste";
      x.selectTrack(0);
      return x.getTrackCount() + " piste(s), " + MediaExtractorProbe.samples(x, 1);
    } finally {
      x.release();
    }
  }

  /** In an application's process, once its activity is in the foreground (ProcessLauncher --probe). */
  public static Object run(Object application) throws Exception {
    for (String file : SOUNDS) Mp4Probe.play(file);
    // Its pictures have no decoder: the sound is played.
    Mp4Probe.play(VP9);
    return null;
  }

  public static void main(String[] args) throws Exception {
    // MediaCodec's constructor takes the thread's looper for its EventHandler.
    Looper.prepareMainLooper();
    extract(AVC, 250000, 0, 100000, 5000000);
    extract(VP9, 450000, 0);
    extract(HEVC, 250000);
    for (String file : SOUNDS) extract(file, 250000, 0, 5000000);
    byte[] file = MediaExtractorProbe.readAll(Mp3Probe.DIRECTORY + SOUNDS[0]);
    MediaCodecProbe.check("en-tête EBML coupé, DocType absent", () -> {
      byte[] b = file.clone();
      b[4] = (byte) 0x80;
      return Mp3Probe.refused(Arrays.copyOf(file, 20)) + ", " + Mp3Probe.refused(b);
    });
    MediaCodecProbe.check("coupé dans les pistes, puis à 1500 octets", () ->
        tracks(Arrays.copyOf(file, 150)) + ", " + tracks(Arrays.copyOf(file, 1500)));
    for (String f : SOUNDS) MediaCodecProbe.check(f + " → MediaCodec", () -> Mp4Probe.decode(f, 0));
    for (String f : SOUNDS) MediaCodecProbe.check(f + " → MediaCodec, dès 150 ms", () -> Mp3Probe.decode(f, null, 150000));
    MediaCodecProbe.check(VP9 + " piste 1 → MediaCodec", () -> MediaExtractorProbe.decodeTrack(Mp3Probe.DIRECTORY + VP9, 1));
  }
}
