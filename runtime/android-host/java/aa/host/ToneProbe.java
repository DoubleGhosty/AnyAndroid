package aa.host;

import android.media.ToneGenerator;

/**
 * Self-test of ToneGenerator (e2e host-tone-generator): a key of the dial pad for 200 ms, a double beep to its end, then a
 * released generator. What the output rendered of them is in the summary of --audio-summary. The samples themselves are
 * checked against AOSP's by tests/unit/test_tone_generator.cpp.
 */
public final class ToneProbe {
  private ToneProbe() {}

  private static final int STREAM_DTMF = 8;
  private static final int TONE_DTMF_5 = 5;
  private static final int TONE_PROP_BEEP2 = 28;

  public static void main(String[] args) throws Exception {
    MediaCodecProbe.check("touche 5 à 80", () -> play(80, TONE_DTMF_5, 200));
    MediaCodecProbe.check("double bip à 100", () -> play(100, TONE_PROP_BEEP2, -1));
    MediaCodecProbe.check("sans volume", () -> play(0, TONE_DTMF_5, 100));
    MediaCodecProbe.check("son inconnu", () -> {
      ToneGenerator g = new ToneGenerator(STREAM_DTMF, 50);
      boolean started = g.startTone(1000);
      g.release();
      return started;
    });
    MediaCodecProbe.check("après release", () -> {
      ToneGenerator g = new ToneGenerator(STREAM_DTMF, 50);
      g.release();
      g.release();
      return g.startTone(TONE_DTMF_5, 100);
    });
  }

  private static String play(int volume, int tone, int ms) throws Exception {
    ToneGenerator g = new ToneGenerator(STREAM_DTMF, volume);
    String out = "session " + (g.getAudioSessionId() > 0) + ", commencé " + g.startTone(tone, ms);
    Thread.sleep(700);
    g.stopTone();
    g.release();
    return out;
  }
}
