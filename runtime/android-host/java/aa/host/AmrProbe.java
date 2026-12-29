package aa.host;

import android.os.Looper;
import java.util.Arrays;

/**
 * Self-test of AMR (e2e host-media-amr): the real MediaExtractor, MediaCodecList and MediaCodec of Android 17 over the
 * bridge's AMRExtractor, MPEG4Extractor and C2SoftAmrDec, on the files of tests/e2e/data/media pushed to
 * /data/local/tmp (half a second of a 440 Hz sine in narrow and wide band, alone and in 3GPP, and a file with comfort
 * noise; how they were made: tests/unit/test_media_amr.cpp). Media Foundation has no part in it. Then MediaPlayer on
 * the same files (e2e process-media-player-amr).
 */
public final class AmrProbe {
  private AmrProbe() {}

  static final String[] FILES = {"sine440-amrnb.amr", "sine440-amrwb.awb", "sine440-amrnb.3gp", "sine440-amrwb.3gp", "amrnb-dtx.amr"};

  /** In an application's process, once its activity is in the foreground (ProcessLauncher --probe). */
  public static Object run(Object application) throws Exception {
    for (String file : FILES) Mp4Probe.play(file);
    return null;
  }

  public static void main(String[] args) throws Exception {
    // MediaCodec's constructor takes the thread's looper for its EventHandler.
    Looper.prepareMainLooper();
    for (String file : FILES) Mp3Probe.extract(file);
    MediaCodecProbe.check("tête seule, trame d'un type inconnu, dernière trame coupée", () -> {
      byte[] file = MediaExtractorProbe.readAll(Mp3Probe.DIRECTORY + FILES[0]);
      byte[] unknown = file.clone();
      unknown[6 + 32] = 0x64;
      return Mp3Probe.refused(Arrays.copyOf(file, 6)) + ", " + Mp3Probe.refused(unknown) + ", " + Mp3Probe.refused(Arrays.copyOf(file, file.length - 1));
    });
    for (String type : new String[] {"audio/3gpp", "audio/amr-wb"}) MediaCodecProbe.check("décodeur " + type, () -> Mp3Probe.capabilities(type));
    for (String file : FILES) MediaCodecProbe.check(file + " → MediaCodec", () -> Mp3Probe.decode(file, null, 0));
    MediaCodecProbe.check(FILES[0] + " → OMX.google.amrnb.decoder, dès 250 ms", () -> Mp3Probe.decode(FILES[0], "OMX.google.amrnb.decoder", 250000));
    MediaCodecProbe.check(FILES[1] + " → OMX.google.amrwb.decoder, dès 250 ms", () -> Mp3Probe.decode(FILES[1], "OMX.google.amrwb.decoder", 250000));
  }
}
