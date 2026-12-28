package aa.host;

import android.media.MediaCodec;
import android.media.MediaExtractor;
import android.media.MediaFormat;
import android.media.MediaMuxer;
import java.io.File;
import java.io.FileInputStream;
import java.io.FileOutputStream;
import java.nio.ByteBuffer;
import java.util.concurrent.Callable;

/**
 * Self-test of MediaMuxer (e2e host-media-muxer): what an application that cuts, turns or joins videos does with the
 * real MediaMuxer of Android 17, on testsrc2-sine440.mp4 (H.264 80x60, five pictures, and AAC mono, ten frames) in
 * /data/local/tmp. The files written are read back by MediaExtractor.
 */
public final class MediaMuxerProbe {
  private MediaMuxerProbe() {}

  // The framework's constants (not copied from the stubs, which declare no constant values).
  static final int MPEG_4 = 0;
  static final int WEBM = 1;
  static final int THREE_GPP = 2;

  static final String COPY = "/data/local/tmp/copie.mp4";

  /** Copies the samples of `tracks` from `fromUs`, their times less that; the tracks keep their order. */
  static void copy(MediaMuxer muxer, int[] tracks, long fromUs, boolean heap) throws Exception {
    MediaExtractor x = MediaExtractorProbe.open(MediaExtractorProbe.MP4);
    int[] to = new int[x.getTrackCount()];
    for (int t : tracks) {
      x.selectTrack(t);
      to[t] = muxer.addTrack(x.getTrackFormat(t));
    }
    muxer.start();
    ByteBuffer buffer = heap ? ByteBuffer.allocate(1 << 16) : ByteBuffer.allocateDirect(1 << 16);
    MediaCodec.BufferInfo info = new MediaCodec.BufferInfo();
    while (true) {
      int n = x.readSampleData(buffer, 0);
      if (n < 0) break;
      info.offset = 0;
      info.size = n;
      info.presentationTimeUs = x.getSampleTime() - fromUs;
      info.flags = x.getSampleFlags();
      if (info.presentationTimeUs >= 0) muxer.writeSampleData(to[x.getSampleTrackIndex()], buffer, info);
      x.advance();
    }
    x.release();
  }

  /** The tracks and samples of a file. */
  static String content(String path) throws Exception {
    MediaExtractor x = MediaExtractorProbe.open(path);
    StringBuilder b = new StringBuilder();
    int tracks = x.getTrackCount();
    for (int t = 0; t < tracks; t++) {
      b.append(t).append(" : ").append(MediaExtractorProbe.describe(x.getTrackFormat(t))).append(" | ");
      x.selectTrack(t);
    }
    b.append(MediaExtractorProbe.samples(x, tracks));
    x.release();
    return b.toString();
  }

  /** The place written in the file ("\u00a9xyz": a text length, a language, then the text). */
  static String place(String path) throws Exception {
    String file = new String(MediaExtractorProbe.readAll(path), "ISO-8859-1");
    int at = file.indexOf("\u00a9xyz");
    return at < 0 ? "aucun" : file.substring(at + 8, at + 8 + file.charAt(at + 5));
  }

  static String refusal(Callable<Object> body) {
    try {
      return "accepté : " + body.call();
    } catch (Throwable t) {
      return t.getClass().getSimpleName() + " « " + t.getMessage() + " »";
    }
  }

  public static void main(String[] args) throws Exception {
    MediaCodecProbe.check("copie des deux pistes, tournée, avec un lieu", () -> {
      MediaMuxer muxer = new MediaMuxer(COPY, MPEG_4);
      muxer.setOrientationHint(90);
      muxer.setLocation(48.8584f, -2.2945f);
      copy(muxer, new int[] {0, 1}, 0, false);
      muxer.stop();
      muxer.release();
      return "lieu " + place(COPY) + " ; " + content(COPY);
    });
    MediaCodecProbe.check("mêmes échantillons que l'original", () -> {
      String before = content(MediaExtractorProbe.MP4);
      String after = content(COPY);
      return before.substring(before.indexOf("ordre")).equals(after.substring(after.indexOf("ordre")));
    });
    MediaCodecProbe.check("le son seul, par un descripteur et un tampon du tas", () -> {
      try (FileOutputStream out = new FileOutputStream("/data/local/tmp/son.m4a")) {
        MediaMuxer muxer = new MediaMuxer(out.getFD(), MPEG_4);
        copy(muxer, new int[] {1}, 0, true);
        muxer.release(); // stops it
      }
      return content("/data/local/tmp/son.m4a");
    });
    MediaCodecProbe.check("coupée à 100 ms : la vidéo attend son image clé", () -> {
      MediaMuxer muxer = new MediaMuxer("/data/local/tmp/coupe.3gp", THREE_GPP);
      copy(muxer, new int[] {0, 1}, 100000, false);
      String end = refusal(() -> {
        muxer.stop();
        return "stop";
      });
      muxer.release();
      return end + " ; " + content("/data/local/tmp/coupe.3gp");
    });
    errors();
    System.out.println("fin");
  }

  static void errors() throws Exception {
    String path = "/data/local/tmp/refus.mp4";
    MediaCodecProbe.check("WebM", () -> refusal(() -> new MediaMuxer(path, WEBM)));
    MediaCodecProbe.check("format inconnu", () -> refusal(() -> new MediaMuxer(path, 99)));
    MediaCodecProbe.check("descripteur en lecture", () -> {
      try (FileInputStream in = new FileInputStream(MediaExtractorProbe.MP4)) {
        return refusal(() -> new MediaMuxer(in.getFD(), MPEG_4));
      }
    });
    MediaCodecProbe.check("sans piste", () -> {
      MediaMuxer muxer = new MediaMuxer(path, MPEG_4);
      return refusal(() -> {
        muxer.start();
        return "start";
      });
    });
    MediaCodecProbe.check("format refusé", () -> {
      MediaMuxer muxer = new MediaMuxer(path, MPEG_4);
      return refusal(() -> muxer.addTrack(MediaFormat.createVideoFormat("video/x-vnd.on2.vp9", 80, 60))) + " ; "
          + refusal(() -> muxer.addTrack(MediaFormat.createVideoFormat("video/avc", 0, 60)));
    });
    MediaCodecProbe.check("orientation et lieu", () -> {
      MediaMuxer muxer = new MediaMuxer(path, MPEG_4);
      return refusal(() -> {
        muxer.setOrientationHint(45);
        return "45";
      }) + " ; " + refusal(() -> {
        muxer.setLocation(91, 0);
        return "91";
      });
    });
    MediaCodecProbe.check("sans configuration du codec", () -> {
      MediaMuxer muxer = new MediaMuxer(path, MPEG_4);
      int track = muxer.addTrack(MediaFormat.createAudioFormat("audio/mp4a-latm", 44100, 1));
      MediaCodec.BufferInfo info = new MediaCodec.BufferInfo();
      ByteBuffer sample = ByteBuffer.allocateDirect(16);
      info.size = 16;
      String s = refusal(() -> {
        muxer.writeSampleData(track, sample, info);
        return "avant start";
      });
      muxer.start();
      s += " ; " + refusal(() -> {
        info.size = 17;
        muxer.writeSampleData(track, sample, info);
        return "17 octets sur 16";
      });
      info.size = 16;
      s += " ; " + refusal(() -> {
        muxer.writeSampleData(track + 1, sample, info);
        return "autre piste";
      });
      muxer.writeSampleData(track, sample, info);
      s += " ; stop : " + refusal(() -> {
        muxer.stop();
        return "accepté";
      });
      muxer.release();
      return s;
    });
    new File(path).delete();
  }
}
