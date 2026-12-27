package aa.host;

import android.media.MediaCodec;
import android.media.MediaExtractor;
import android.media.MediaFormat;
import android.os.Looper;
import java.io.ByteArrayOutputStream;
import java.nio.ByteBuffer;
import java.util.Arrays;

/**
 * Self-test of FLAC (e2e host-media-flac, process-media-player-flac): MediaExtractor, which decodes it,
 * MediaCodec on its raw track, c2.android.flac.decoder on its frames, then MediaPlayer. The files are
 * those of tests/e2e/data/media pushed to /data/local/tmp (how they were made and what is known of
 * them: tests/unit/test_media_flac.cpp).
 */
public final class FlacProbe {
  private FlacProbe() {}

  static final String S16 = "sine440-s16.flac";
  static final String S24 = "sine440-s24.flac";
  /** The bytes before the first frame, then each frame's (ffprobe). */
  static final int[] SIZES_16 = {75, 2272, 2276, 2274, 1551};
  static final int[] SIZES_24 = {60, 1272, 1006, 1084, 1274, 277};

  static final int ENCODING_PCM_16BIT = 2;
  static final int ENCODING_PCM_FLOAT = 4;

  /** The frames of a file through c2.android.flac.decoder, as an application that has cut it itself. */
  static String frames(String file, int[] sizes, int rate, int channels, int encoding, boolean csd) throws Exception {
    return frames(MediaExtractorProbe.readAll(Mp3Probe.DIRECTORY + file), sizes, rate, channels, encoding, csd);
  }

  static String frames(byte[] all, int[] sizes, int rate, int channels, int encoding, boolean csd) throws Exception {
    MediaFormat format = MediaFormat.createAudioFormat("audio/flac", rate, channels);
    format.setInteger("pcm-encoding", encoding);
    if (csd) format.setByteBuffer("csd-0", ByteBuffer.wrap(Arrays.copyOf(all, sizes[0])));
    MediaCodec codec = MediaCodec.createDecoderByType("audio/flac");
    String name = codec.getName();
    codec.configure(format, null, null, 0);
    codec.start();
    MediaCodec.BufferInfo info = new MediaCodec.BufferInfo();
    ByteArrayOutputStream pcm = new ByteArrayOutputStream();
    String output = "";
    int capacity = 0;
    int buffers = 0;
    int empty = 0;
    int next = csd ? 1 : 0;
    int at = csd ? sizes[0] : 0;
    boolean ended = false;
    for (int round = 0; round < 10000 && !ended; round++) {
      int in = next > sizes.length ? -1 : codec.dequeueInputBuffer(10000);
      if (in >= 0 && next == sizes.length) {
        codec.queueInputBuffer(in, 0, 0, 0, MediaExtractorProbe.FLAG_END_OF_STREAM);
        next++;
      } else if (in >= 0) {
        ByteBuffer b = codec.getInputBuffer(in);
        capacity = b.capacity();
        b.put(all, at, sizes[next]);
        codec.queueInputBuffer(in, 0, sizes[next], next * 1000L, next == 0 ? MediaCodecProbe.FLAG_CODEC_CONFIG : 0);
        at += sizes[next++];
      }
      int out = codec.dequeueOutputBuffer(info, 10000);
      if (out == MediaCodecProbe.OUTPUT_FORMAT_CHANGED) {
        output += MediaExtractorProbe.describe(codec.getOutputFormat());
      } else if (out >= 0) {
        byte[] data = new byte[info.size];
        ByteBuffer b = codec.getOutputBuffer(out);
        b.position(info.offset);
        b.get(data);
        pcm.write(data, 0, data.length);
        codec.releaseOutputBuffer(out, false);
        ended = (info.flags & MediaExtractorProbe.FLAG_END_OF_STREAM) != 0;
        if (data.length > 0) buffers++;
        else if (!ended) empty++;
      }
    }
    codec.stop();
    codec.release();
    byte[] sound = pcm.toByteArray();
    // The first channel, 16 bits a sample.
    int width = encoding == ENCODING_PCM_FLOAT ? 4 : 2;
    ByteBuffer from = ByteBuffer.wrap(sound).order(java.nio.ByteOrder.LITTLE_ENDIAN);
    int count = sound.length / width / channels;
    ByteBuffer mono = ByteBuffer.allocate(count * 2).order(java.nio.ByteOrder.LITTLE_ENDIAN);
    for (int i = 0; i < count; i++) {
      int p = i * channels * width;
      mono.putShort(width == 4 ? (short) (from.getFloat(p) * 32768) : from.getShort(p));
    }
    return name + ", tampon de " + capacity + " octets, " + output + ", " + buffers + " tampons" + (empty > 0 ? " et " + empty + " vides" : "") + ", fin " + ended + ", " + count
        + " échantillons par canal, crc " + MediaCodecProbe.crc(sound) + ", tonalité " + MediaCodecProbe.tone(mono.array(), rate) + " Hz";
  }

  static byte[] with(byte[] file, int at, int value) {
    byte[] b = file.clone();
    b[at] = (byte) value;
    return b;
  }

  /** What an extractor makes of a file whose bytes are given: its samples. */
  static String samples(byte[] file) throws Exception {
    MediaExtractor x = new MediaExtractor();
    try {
      x.setDataSource(new MediaExtractorProbe.Bytes(file));
      x.selectTrack(0);
      return MediaExtractorProbe.samples(x, 1);
    } finally {
      x.release();
    }
  }

  /** In an application's process, once its activity is in the foreground (ProcessLauncher --probe). */
  public static Object run(Object application) throws Exception {
    for (String file : new String[] {S16, S24}) Mp4Probe.play(file);
    return null;
  }

  public static void main(String[] args) throws Exception {
    // MediaCodec's constructor takes the thread's looper for its EventHandler.
    Looper.prepareMainLooper();
    Mp4Probe.extract(S16, 250000, 0, 92880, 5000000);
    Mp4Probe.extract(S24, 50000, 0, 99999, 100000);
    byte[] file = MediaExtractorProbe.readAll(Mp3Probe.DIRECTORY + S24);
    MediaCodecProbe.check("bloc de métadonnées sans fin, 20 bits, fichier coupé dans STREAMINFO", () ->
        Mp3Probe.refused(with(file, 42, 0x04)) + ", " + Mp3Probe.refused(with(file, 21, 0x30)) + ", "
            + Mp3Probe.refused(Arrays.copyOf(file, 40)));
    MediaCodecProbe.check("coupé à 3000 octets", () -> samples(Arrays.copyOf(file, 3000)));
    MediaCodecProbe.check("somme de la deuxième trame fausse", () -> samples(with(file, 2337, file[2337] ^ 1)));
    MediaCodecProbe.check("somme de la première trame fausse", () -> samples(with(file, 1331, file[1331] ^ 1)));
    MediaCodecProbe.check("décodeur", () -> Mp3Probe.capabilities("audio/flac"));
    for (String f : new String[] {S16, S24}) MediaCodecProbe.check(f + " → MediaCodec", () -> Mp3Probe.decode(f, null, 0));
    MediaCodecProbe.check(S16 + " → MediaCodec, dès 100 ms", () -> Mp3Probe.decode(S16, null, 100000));
    MediaCodecProbe.check("trames de " + S16 + ", csd-0", () -> frames(S16, SIZES_16, 44100, 2, ENCODING_PCM_16BIT, true));
    MediaCodecProbe.check("trames de " + S24 + ", tampon de configuration", () -> frames(S24, SIZES_24, 48000, 1, ENCODING_PCM_16BIT, false));
    MediaCodecProbe.check("trames de " + S24 + ", virgule flottante", () -> frames(S24, SIZES_24, 48000, 1, ENCODING_PCM_FLOAT, true));
    MediaCodecProbe.check("somme de la troisième trame fausse, dans le décodeur", () ->
        frames(with(file, 3421, file[3421] ^ 1), SIZES_24, 48000, 1, ENCODING_PCM_16BIT, true));
  }
}
