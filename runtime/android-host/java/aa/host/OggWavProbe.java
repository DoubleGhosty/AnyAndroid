package aa.host;

import android.media.MediaCodec;
import android.media.MediaExtractor;
import android.media.MediaFormat;
import android.os.Looper;
import java.io.FileOutputStream;
import java.nio.ByteBuffer;
import java.nio.ByteOrder;
import java.util.Arrays;
import java.util.Random;

/**
 * Self-test of Ogg and WAV (e2e host-media-ogg-wav): the real MediaExtractor of Android 17 over the
 * bridge's OggExtractor and WAVExtractor, and its MediaCodec over C2SoftVorbisDec, C2SoftOpusDec and C2SoftRawDec, on
 * the files of tests/e2e/data/media pushed to /data/local/tmp (a 440 Hz sine each; how they were made
 * and what is known of them: tests/unit/test_media_ogg_wav.cpp and test_media_opus.cpp), on two sounds of the system image
 * and on a longer WAV made here: their formats, samples and seeks, files that are broken or not
 * decoded, the codecs' descriptions, and the sound an application gets by the two classes. Media
 * Foundation has no part in it.
 */
public final class OggWavProbe {
  private OggWavProbe() {}

  static final String[] OGG = {"sine440-vorbis.ogg", "sine440-vorbis-stereo.ogg", "sine440-opus.opus",
      "/product/media/audio/ui/Effect_Tick.ogg", "/product/media/audio/alarms/Alarm_Beep_02.ogg"};

  static final String[] OPUS = {"sine440-opus-silk.opus", "tones-opus-5.1.opus"};

  static final String[] WAV = {"sine440-u8.wav", "sine440-s16.wav", "sine440-s24.wav", "sine440-s32.wav", "sine440-f32.wav"};

  /** A second of a stereo 440 Hz sine at 44100 Hz as a WAV file of that format and width. */
  static byte[] wav(int format, int bits) {
    int size = 44100 * 2 * bits / 8;
    ByteBuffer b = ByteBuffer.allocate(44 + size).order(ByteOrder.LITTLE_ENDIAN);
    b.put("RIFF".getBytes()).putInt(36 + size).put("WAVEfmt ".getBytes()).putInt(16);
    b.putShort((short) format).putShort((short) 2).putInt(44100).putInt(44100 * 2 * bits / 8).putShort((short) (bits / 4)).putShort((short) bits);
    b.put("data".getBytes()).putInt(size);
    for (int i = 0; i < 44100 * 2; i++) {
      short v = (short) (4096 * Math.sin(2 * Math.PI * 440 * (i / 2) / 44100));
      if (bits == 16) b.putShort(v);
      else b.put((byte) (v >> 8));
    }
    return b.array();
  }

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

  /**
   * MediaPlayer on the same files (e2e process-media-player-ogg-wav), in an application's process once its
   * activity is in the foreground (ProcessLauncher --probe).
   */
  public static Object run(Object application) {
    for (String file : new String[] {OGG[0], OGG[1], OGG[4], WAV[0], WAV[4], OGG[2], OPUS[0], OPUS[1]}) {
      MediaExtractorProbe.play(file.startsWith("/") ? file : Mp3Probe.DIRECTORY + file);
    }
    return null;
  }

  /** What MediaCodec makes of an Opus file whose three csd are in csd-0 ("AOPUSHDR"...): its number of samples. */
  static String unified(String file) throws Exception {
    MediaExtractor x = Mp3Probe.open(file);
    MediaFormat format = x.getTrackFormat(0);
    ByteBuffer csd = ByteBuffer.allocate(200).order(ByteOrder.LITTLE_ENDIAN);
    String[] markers = {"AOPUSHDR", "AOPUSDLY", "AOPUSPRL"};
    for (int i = 0; i < 3; i++) {
      ByteBuffer part = format.getByteBuffer("csd-" + i);
      csd.put(markers[i].getBytes()).putLong(part.remaining()).put(part);
    }
    csd.flip();
    MediaFormat one = MediaFormat.createAudioFormat("audio/opus", 48000, format.getInteger("channel-count"));
    one.setByteBuffer("csd-0", csd);
    MediaCodec codec = MediaCodec.createDecoderByType("audio/opus");
    codec.configure(one, null, null, 0);
    codec.start();
    MediaCodec.BufferInfo info = new MediaCodec.BufferInfo();
    long bytes = 0;
    int buffers = 0;
    boolean ended = false;
    boolean fed = false;
    for (int round = 0; round < 10000 && !ended; round++) {
      int in = fed ? -1 : codec.dequeueInputBuffer(10000);
      if (in >= 0) {
        int n = x.readSampleData(codec.getInputBuffer(in), 0);
        fed = n < 0;
        codec.queueInputBuffer(in, 0, Math.max(n, 0), fed ? 0 : x.getSampleTime(), fed ? MediaExtractorProbe.FLAG_END_OF_STREAM : 0);
        x.advance();
      }
      int out = codec.dequeueOutputBuffer(info, 10000);
      if (out < 0) continue;
      bytes += info.size;
      if (info.size > 0) buffers++;
      ended = (info.flags & MediaExtractorProbe.FLAG_END_OF_STREAM) != 0;
      codec.releaseOutputBuffer(out, false);
    }
    codec.stop();
    codec.release();
    x.release();
    return buffers + " tampons, " + bytes / 2 + " échantillons";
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
    for (String file : OGG) MediaCodecProbe.check(file + " → MediaCodec", () -> Mp3Probe.decode(file, null, 0));
    MediaCodecProbe.check(OGG[0] + " → OMX.google.vorbis.decoder, dès 250 ms", () -> Mp3Probe.decode(OGG[0], "OMX.google.vorbis.decoder", 250000));
    MediaCodecProbe.check("décodeur Opus", () -> Mp3Probe.capabilities("audio/opus"));
    MediaCodecProbe.check(OGG[2] + " → OMX.google.opus.decoder, dès 250 ms", () -> Mp3Probe.decode(OGG[2], "OMX.google.opus.decoder", 250000));
    for (String file : OPUS) {
      Mp3Probe.extract(file);
      MediaCodecProbe.check(file + " → MediaCodec", () -> Mp3Probe.decode(file, null, 0));
    }
    // The headers in one buffer, the packets behind it: as MediaMuxer's and the encoder's csd-0 are.
    MediaCodecProbe.check(OGG[2] + ", en-tête unifié", () -> unified(OGG[2]));

    for (String file : WAV) Mp3Probe.extract(file);
    try (FileOutputStream out = new FileOutputStream(Mp3Probe.DIRECTORY + "long.wav")) {
      out.write(wav(1, 16));
    }
    Mp3Probe.extract("long.wav");
    MediaCodecProbe.check("WAV : octets au hasard, coupé dans le format, coupé dans le son, A-law, µ-law, MS-GSM", () -> {
      byte[] whole = wav(1, 16);
      return tracks(noise("RIFF....WAVE")) + ", " + tracks(Arrays.copyOf(whole, 30)) + ", " + tracks(Arrays.copyOf(whole, 1000)) + ", "
          + tracks(wav(6, 8)) + ", " + tracks(wav(7, 8)) + ", " + tracks(wav(0x31, 8));
    });
    MediaCodecProbe.check("décodeur PCM", () -> Mp3Probe.capabilities("audio/raw"));
    for (String file : WAV) MediaCodecProbe.check(file + " → MediaCodec", () -> Mp3Probe.decode(file, null, 0));
    MediaCodecProbe.check("long.wav → OMX.google.raw.decoder, dès 250 ms", () -> Mp3Probe.decode("long.wav", "OMX.google.raw.decoder", 250000));
  }
}
