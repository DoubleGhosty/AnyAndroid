package aa.host;

import android.media.MediaCodec;
import android.media.MediaCodecInfo;
import android.media.MediaCodecList;
import android.media.MediaExtractor;
import android.media.MediaFormat;
import android.os.Looper;
import java.io.ByteArrayOutputStream;
import java.nio.ByteBuffer;
import java.util.ArrayList;
import java.util.Arrays;
import java.util.List;
import java.util.Random;

/**
 * Self-test of MP3 (e2e host-media-mp3): the real MediaExtractor, MediaCodecList and MediaCodec of
 * Android 17 over the bridge's MP3Extractor and C2SoftMp3Dec, on the files of tests/e2e/data/media
 * pushed to /data/local/tmp (half a second of a 440 Hz sine each; how they were made and what is
 * known of them: tests/unit/test_media_mp3.cpp): their formats, samples and seeks, files that are not
 * MP3, the codec's description, and the sound an application gets by the two classes. Media
 * Foundation has no part in it. Then MediaPlayer on the same files (e2e process-media-player-mp3).
 */
public final class Mp3Probe {
  private Mp3Probe() {}

  static final String DIRECTORY = "/data/local/tmp/";
  static final String[] FILES = {"sine440-cbr48.mp3", "sine440-vbr-xing.mp3", "sine440-info-id3.mp3"};

  static MediaExtractor open(String file) throws Exception {
    MediaExtractor x = MediaExtractorProbe.open(file.startsWith("/") ? file : DIRECTORY + file);
    x.selectTrack(0);
    return x;
  }

  /** Where seekTo leads in the three modes: time and size of the sample, once when they agree. */
  static String seek(MediaExtractor x, long time) {
    List<String> found = new ArrayList<>();
    for (int mode = 0; mode < 3; mode++) {
      x.seekTo(time, mode);
      String s = x.getSampleTime() < 0 ? "fin" : x.getSampleTime() + " µs (" + x.getSampleSize() + " octets)";
      if (!found.contains(s)) found.add(s);
    }
    return time + " → " + String.join(" ou ", found);
  }

  static void extract(String file) {
    MediaCodecProbe.check(file, () -> {
      MediaExtractor x = open(file);
      String s = x.getTrackCount() + " piste : " + MediaExtractorProbe.describe(x.getTrackFormat(0)) + " ; "
          + MediaExtractorProbe.samples(x, 1) + " ; métriques " + x.getMetrics();
      x.release();
      return s;
    });
    MediaCodecProbe.check(file + ", seekTo", () -> {
      MediaExtractor x = open(file);
      List<String> s = new ArrayList<>();
      for (long time : new long[] {250000, 100000, 0, 5000000}) s.add(seek(x, time));
      x.release();
      return String.join(", ", s);
    });
  }

  static String refused(byte[] bytes) throws Exception {
    MediaExtractor x = new MediaExtractor();
    try {
      x.setDataSource(new MediaExtractorProbe.Bytes(bytes));
      return "acceptés";
    } catch (java.io.IOException e) {
      return e.getClass().getSimpleName();
    } finally {
      x.release();
    }
  }

  static String capabilities(String type) {
    for (MediaCodecInfo info : new MediaCodecList(MediaExtractorProbe.ALL_CODECS).getCodecInfos()) {
      if (!Arrays.asList(info.getSupportedTypes()).contains(type)) continue;
      MediaCodecInfo.CodecCapabilities c = info.getCapabilitiesForType(type);
      MediaCodecInfo.AudioCapabilities a = c.getAudioCapabilities();
      return info.getName() + ", encodeur " + info.isEncoder() + ", canaux " + a.getMaxInputChannelCount() + ", débits " + a.getBitrateRange()
          + ", fréquences " + Arrays.toString(a.getSupportedSampleRates()) + ", profils " + c.profileLevels.length;
    }
    return "absent";
  }

  static String decode(String file, String codecName, long from) throws Exception {
    return decode(file, codecName, from, new byte[1][]);
  }

  /** `file` through MediaCodec from `from` µs, as an application plays it; its first channel in `sound`. */
  static String decode(String file, String codecName, long from, byte[][] sound) throws Exception {
    MediaExtractor x = open(file);
    if (from > 0) x.seekTo(from, MediaExtractorProbe.SEEK_TO_CLOSEST_SYNC);
    MediaFormat format = x.getTrackFormat(0);
    MediaCodec codec = codecName != null ? MediaCodec.createByCodecName(codecName) : MediaCodec.createDecoderByType(format.getString("mime"));
    codec.configure(format, null, null, 0);
    codec.start();
    MediaCodec.BufferInfo info = new MediaCodec.BufferInfo();
    List<String> formats = new ArrayList<>();
    List<Long> times = new ArrayList<>();
    ByteArrayOutputStream pcm = new ByteArrayOutputStream();
    boolean inputDone = false;
    boolean outputDone = false;
    int rate = 0;
    int channels = 1;
    for (int round = 0; round < 10000 && !outputDone; round++) {
      int in = inputDone ? -1 : codec.dequeueInputBuffer(10000);
      if (in >= 0) {
        int n = x.readSampleData(codec.getInputBuffer(in), 0);
        inputDone = n < 0;
        codec.queueInputBuffer(in, 0, Math.max(n, 0), inputDone ? 0 : x.getSampleTime(), inputDone ? MediaExtractorProbe.FLAG_END_OF_STREAM : 0);
        x.advance();
      }
      int out = codec.dequeueOutputBuffer(info, 10000);
      if (out == MediaCodecProbe.OUTPUT_FORMAT_CHANGED) {
        MediaFormat f = codec.getOutputFormat();
        rate = f.getInteger("sample-rate");
        channels = f.getInteger("channel-count");
        formats.add(MediaExtractorProbe.describe(f));
      } else if (out >= 0) {
        byte[] data = new byte[info.size];
        ByteBuffer b = codec.getOutputBuffer(out);
        b.position(info.offset);
        b.get(data);
        pcm.write(data, 0, data.length);
        times.add(info.presentationTimeUs);
        codec.releaseOutputBuffer(out, false);
        outputDone = (info.flags & MediaExtractorProbe.FLAG_END_OF_STREAM) != 0;
      }
    }
    codec.stop();
    codec.release();
    x.release();
    // The first channel; as much of the others. Its tone in the first quarter of a second: later the
    // Xing file is all but silent, and the encoder's noise crosses zero too.
    byte[] all = pcm.toByteArray();
    byte[] mono = new byte[all.length / channels];
    for (int i = 0; i + 1 < mono.length; i += 2) {
      mono[i] = all[i * channels];
      mono[i + 1] = all[i * channels + 1];
    }
    sound[0] = mono;
    return formats + ", " + times.size() + " tampons, pts " + times.get(0) + ", " + times.get(1) + "…, fin " + outputDone + ", " + mono.length / 2
        + " échantillons par canal, tonalité " + MediaCodecProbe.tone(Arrays.copyOf(mono, Math.min(mono.length, rate / 2)), rate) + " Hz";
  }

  /** In an application's process, once its activity is in the foreground (ProcessLauncher --probe). */
  public static Object run(Object application) throws Exception {
    for (String file : FILES) Mp4Probe.play(file);
    // Three frames are not enough for MP3Extractor to know them for MP3.
    Mp4Probe.write("trois-trames.mp3", Arrays.copyOf(MediaExtractorProbe.readAll(DIRECTORY + FILES[0]), 470));
    MediaExtractorProbe.play(DIRECTORY + "trois-trames.mp3");
    return null;
  }

  public static void main(String[] args) throws Exception {
    // MediaCodec's constructor takes the thread's looper for its EventHandler.
    Looper.prepareMainLooper();
    for (String file : FILES) extract(file);
    MediaCodecProbe.check("octets nuls, octets au hasard, MP3 coupé après trois trames", () -> {
      byte[] noise = new byte[300000];
      new Random(440).nextBytes(noise);
      return refused(new byte[300000]) + ", " + refused(noise) + ", "
          + refused(Arrays.copyOf(MediaExtractorProbe.readAll(DIRECTORY + FILES[0]), 470));
    });
    MediaCodecProbe.check("décodeur", () -> capabilities("audio/mpeg"));
    for (String file : FILES) MediaCodecProbe.check(file + " → MediaCodec", () -> decode(file, null, 0));
    MediaCodecProbe.check(FILES[2] + " → OMX.google.mp3.decoder, dès 250 ms", () -> decode(FILES[2], "OMX.google.mp3.decoder", 250000));
  }
}
