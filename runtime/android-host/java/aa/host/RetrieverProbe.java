package aa.host;

import android.graphics.Bitmap;
import android.media.MediaDataSource;
import android.media.MediaMetadataRetriever;
import android.media.ThumbnailUtils;
import android.util.Size;
import java.io.File;
import java.io.FileInputStream;
import java.io.FileOutputStream;
import java.util.ArrayList;
import java.util.List;

/**
 * Self-test of MediaMetadataRetriever and ThumbnailUtils in an application's process, which a path or a descriptor
 * needs (e2e process-media-retriever, ProcessLauncher --probe): the tags of a video and of a song, their covers, and the pictures of the video. The files are those
 * of tests/e2e/data/media pushed to /data/local/tmp; how they were made: tests/unit/test_media_retriever.cpp. The
 * pictures of numbered-tags.mp4 carry their number in the grey of their left half, which is their top half once turned.
 */
public final class RetrieverProbe {
  private RetrieverProbe() {}

  private static final String VIDEO = Mp3Probe.DIRECTORY + "numbered-tags.mp4";
  private static final String SONG = Mp3Probe.DIRECTORY + "cyrillic-tags.mp3";
  private static final String PLAIN = Mp3Probe.DIRECTORY + "testsrc2-sine440.mp4";

  private interface Body {
    Object of(MediaMetadataRetriever r) throws Exception;
  }

  private static void check(String label, String path, Body body) {
    MediaCodecProbe.check(label, () -> {
      try (MediaMetadataRetriever r = new MediaMetadataRetriever()) {
        if (path != null) r.setDataSource(path);
        return body.of(r);
      }
    });
  }

  /** Every key that has an answer. */
  private static String all(MediaMetadataRetriever r) {
    List<String> out = new ArrayList<>();
    for (int key = 0; key <= 45; key++) {
      String value = r.extractMetadata(key);
      if (value != null) out.add(key + "=" + value);
    }
    byte[] cover = r.getEmbeddedPicture();
    return String.join(" | ", out) + " | pochette " + (cover == null ? "aucune" : cover.length + " octets, " + new String(cover, 1, 3));
  }

  /** The number of a picture, its size and its colours: the light is at the bottom right once turned. */
  private static String describe(Bitmap b) {
    if (b == null) return "aucune";
    int w = b.getWidth(), h = b.getHeight();
    int grey = b.getPixel(w / 3, h / 5) >> 8 & 0xff;
    int light = b.getPixel(w * 3 / 4, h * 7 / 8) & 0xff, dark = b.getPixel(w / 8, h * 7 / 8) & 0xff;
    return "n° " + Math.round((grey * 219.0 / 255 + 16 - 40) / 8) + " " + w + "x" + h + " " + b.getConfig()
        + (light > 180 && dark < 110 ? "" : " MAL TOURNÉE " + light + " " + dark);
  }

  private static void copyWithHead(String from, String to, int head) throws Exception {
    byte[] file = MediaExtractorProbe.readAll(from);
    try (FileOutputStream out = new FileOutputStream(to)) {
      out.write(new byte[head]);
      out.write(file);
      out.write(new byte[50]);
    }
  }

  private static void sayings() throws Exception {
    check("vidéo", VIDEO, RetrieverProbe::all);
    check("chanson", SONG, RetrieverProbe::all);
    check("sans étiquette", PLAIN, RetrieverProbe::all);
    check("descripteur avec décalage", null, r -> {
      String moved = Mp3Probe.DIRECTORY + "decale.bin";
      copyWithHead(SONG, moved, 77);
      try (FileInputStream in = new FileInputStream(moved)) {
        r.setDataSource(in.getFD(), 77, new File(SONG).length());
      }
      return r.extractMetadata(7) + ", " + r.extractMetadata(9) + " ms";
    });
    byte[] song = MediaExtractorProbe.readAll(SONG);
    int[] closed = new int[1];
    check("MediaDataSource", null, r -> {
      r.setDataSource(new MediaDataSource() {
        @Override
        public int readAt(long position, byte[] buffer, int offset, int size) {
          if (position >= song.length) return -1;
          int n = (int) Math.min(size, song.length - position);
          System.arraycopy(song, (int) position, buffer, offset, n);
          return n;
        }

        @Override
        public long getSize() {
          return song.length;
        }

        @Override
        public void close() {
          closed[0]++;
        }
      });
      return r.extractMetadata(2) + ", fermée " + closed[0] + " fois";
    });
    System.out.println("MediaDataSource après release : fermée " + closed[0] + " fois");
    check("deux sources", SONG, r -> {
      String first = r.extractMetadata(7);
      r.setDataSource(VIDEO);
      return first + ", puis " + r.extractMetadata(7);
    });
    check("sans source", null, r -> r.extractMetadata(7) + ", " + r.getEmbeddedPicture());
    check("fichier absent", Mp3Probe.DIRECTORY + "absent.mp4", RetrieverProbe::all);
    check("ni son ni image", "/system/build.prop", RetrieverProbe::all);
    check("source refusée, l'autre reste", SONG, r -> {
      String refusal = MediaCodecProbe.thrown(() -> {
        r.setDataSource("/system/build.prop");
        return null;
      });
      return refusal + ", " + r.extractMetadata(7);
    });
    check("décalage au-delà du fichier", null, r -> {
      try (FileInputStream in = new FileInputStream(SONG)) {
        r.setDataSource(in.getFD(), 1 << 20, 10);
      }
      return "accepté";
    });
    check("relâché", VIDEO, r -> {
      r.release();
      return r.extractMetadata(7);
    });
    check("image d'un fichier qui n'en a pas", VIDEO, r -> r.getImageAtIndex(0));
    check("photo d'une chanson", SONG, r -> describe(r.getFrameAtTime()));
    MediaCodecProbe.check("ThumbnailUtils, chanson", () -> {
      Bitmap b = ThumbnailUtils.createAudioThumbnail(new File(SONG), new Size(64, 64), null);
      return b.getWidth() + "x" + b.getHeight() + " " + Integer.toHexString(b.getPixel(4, 4));
    });
  }

  private static void frames() {
    check("sans heure", VIDEO, r -> describe(r.getFrameAtTime()));
    check("950 ms, les quatre options", VIDEO, r -> {
      List<String> out = new ArrayList<>();
      for (int option = 0; option < 4; option++) out.add(describe(r.getFrameAtTime(950000, option)));
      return String.join(" ; ", out);
    });
    check("740 ms au plus près", VIDEO, r -> describe(r.getFrameAtTime(740000, 3)));
    check("par numéro", VIDEO, r -> describe(r.getFrameAtIndex(7)) + " ; " + describe(r.getFrameAtIndex(8)) + " ; " + describe(r.getFrameAtIndex(1)));
    check("cinq de suite", VIDEO, r -> {
      List<String> out = new ArrayList<>();
      for (Bitmap b : r.getFramesAtIndex(9, 5)) out.add(describe(b));
      return String.join(" ; ", out);
    });
    check("numéro 20", VIDEO, r -> describe(r.getFrameAtIndex(20)));
    check("dans 40x40", VIDEO, r -> describe(r.getScaledFrameAtTime(1500000, 3, 40, 40)));
    check("RGB_565", VIDEO, r -> {
      MediaMetadataRetriever.BitmapParams p = new MediaMetadataRetriever.BitmapParams();
      p.setPreferredConfig(Bitmap.Config.RGB_565);
      Bitmap b = r.getFrameAtTime(500000, 3, p);
      return describe(b) + ", annoncé " + p.getActualConfig();
    });
    MediaCodecProbe.check("ThumbnailUtils, vidéo sans pochette", () -> {
      Bitmap b = ThumbnailUtils.createVideoThumbnail(new File(PLAIN), new Size(40, 40), null);
      return b.getWidth() + "x" + b.getHeight();
    });
    MediaCodecProbe.check("ThumbnailUtils, vidéo avec pochette", () -> {
      Bitmap b = ThumbnailUtils.createVideoThumbnail(new File(VIDEO), new Size(64, 64), null);
      return b.getWidth() + "x" + b.getHeight() + " " + Integer.toHexString(b.getPixel(4, 4));
    });
  }

  public static Object run(Object application) throws Exception {
    sayings();
    if (!Mp4Probe.skipped()) frames();
    return null;
  }
}
