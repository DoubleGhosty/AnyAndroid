package aa.host;

import android.media.MediaExtractor;
import android.os.Looper;
import java.util.Arrays;
import java.util.Random;

/**
 * Self-test of Ogg (e2e host-media-ogg-wav): the real MediaExtractor of Android 17 over the bridge's
 * OggExtractor, and its MediaCodec over C2SoftVorbisDec, on the files of tests/e2e/data/media pushed to /data/local/tmp (half a second of a
 * 440 Hz sine each; how they were made and what is known of them:
 * tests/unit/test_media_ogg_wav.cpp) and on two sounds of the system image: their formats, samples
 * and seeks, files that are broken, the codec's description, and the sound an application gets by the
 * two classes. Media Foundation has no part in it.
 */
public final class OggWavProbe {
  private OggWavProbe() {}

  static final String[] OGG = {"sine440-vorbis.ogg", "sine440-vorbis-stereo.ogg", "sine440-opus.opus",
      "/product/media/audio/ui/Effect_Tick.ogg", "/product/media/audio/alarms/Alarm_Beep_02.ogg"};

  /** The number of tracks of bytes given to an extractor, or the exception. */
  static String tracks(byte[] bytes) throws Exception {
    MediaExtractor x = new MediaExtractor();
    try {
      x.setDataSource(new MediaExtractorProbe.Bytes(bytes));
      return x.getTrackCount() + " piste(s)";
    } catch (java.io.IOException e) {
      return e.getClass().getSimpleName();
    } finally {
      x.release();
    }
  }

  static byte[] noise(String magic) {
    byte[] noise = new byte[300000];
    new Random(440).nextBytes(noise);
    for (int i = 0; i < magic.length(); i++) noise[i] = (byte) magic.charAt(i);
    return noise;
  }

  public static void main(String[] args) throws Exception {
    // MediaCodec's constructor takes the thread's looper for its EventHandler.
    Looper.prepareMainLooper();
    for (String file : OGG) Mp3Probe.extract(file);
    MediaCodecProbe.check("Ogg : octets au hasard, coupé dans les en-têtes, dernière page coupée", () -> {
      byte[] whole = MediaExtractorProbe.readAll(Mp3Probe.DIRECTORY + OGG[0]);
      return tracks(noise("OggS")) + ", " + tracks(Arrays.copyOf(whole, 2000)) + ", " + tracks(Arrays.copyOf(whole, whole.length - 10));
    });
    MediaCodecProbe.check("décodeur Vorbis", () -> Mp3Probe.capabilities("audio/vorbis"));
    for (String file : OGG) {
      if (!file.endsWith(".opus")) MediaCodecProbe.check(file + " → MediaCodec", () -> Mp3Probe.decode(file, null, 0));
    }
    MediaCodecProbe.check(OGG[0] + " → OMX.google.vorbis.decoder, dès 250 ms", () -> Mp3Probe.decode(OGG[0], "OMX.google.vorbis.decoder", 250000));
    MediaCodecProbe.check(OGG[2] + " → MediaCodec (pas de décodeur Opus)", () -> Mp3Probe.decode(OGG[2], null, 0));
  }
}
