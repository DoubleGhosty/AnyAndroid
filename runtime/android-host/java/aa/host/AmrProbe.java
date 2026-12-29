package aa.host;

import android.content.Context;
import android.media.MediaCodec;
import android.media.MediaCodecInfo;
import android.media.MediaCodecList;
import android.media.MediaFormat;
import android.media.MediaMuxer;
import android.media.MediaPlayer;
import android.media.MediaRecorder;
import android.os.Looper;
import java.io.File;
import java.nio.ByteBuffer;
import java.nio.ByteOrder;
import java.util.Arrays;
import java.util.concurrent.atomic.AtomicBoolean;

/**
 * Self-test of AMR (e2e host-media-amr): the real MediaExtractor, MediaCodecList and MediaCodec of Android 17 over the
 * bridge's AMRExtractor, MPEG4Extractor and C2SoftAmrDec, on the files of tests/e2e/data/media pushed to
 * /data/local/tmp (half a second of a 440 Hz sine in narrow and wide band, alone and in 3GPP, and a file with comfort
 * noise; how they were made: tests/unit/test_media_amr.cpp), then the encoder, C2SoftAmrNbEnc, at each of its rates.
 * Media Foundation has no part in it. Then MediaPlayer on the same files (e2e process-media-player-amr), and
 * MediaRecorder with the settings it has by default ({@link Recorder}).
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
    encoder();
  }

  // --- The encoder ----------------------------------------------------------------------------------

  private static final int RATE = 8000, FRAME = 160, FRAMES = 50;

  private static MediaFormat narrow(int bitrate) {
    MediaFormat f = MediaFormat.createAudioFormat("audio/3gpp", RATE, 1);
    f.setInteger("bitrate", bitrate);
    return f;
  }

  /** A second of a sine of 1000 Hz at half scale, two frames in each buffer. */
  private static MediaEncoderProbe.Encoded encode(int bitrate) throws Exception {
    MediaCodec codec = MediaCodec.createEncoderByType("audio/3gpp");
    try {
      codec.configure(narrow(bitrate), null, null, MediaEncoderProbe.CONFIGURE_ENCODE);
      codec.start();
      return MediaEncoderProbe.encode(codec, FRAMES / 2, 2 * FRAME * 1000000L / RATE, (c, index, n) -> {
        ByteBuffer b = c.getInputBuffer(index).order(ByteOrder.LITTLE_ENDIAN);
        b.clear();
        for (int i = 0; i < 2 * FRAME; i++) b.putShort((short) (16384 * Math.sin(2 * Math.PI * 1000 * (2 * FRAME * n + i) / RATE)));
        return 4 * FRAME;
      }, null);
    } finally {
      codec.release();
    }
  }

  private static void encoder() {
    MediaCodecList list = new MediaCodecList(MediaExtractorProbe.ALL_CODECS);
    MediaCodecProbe.check("encodeur AMR NB", () -> {
      MediaCodecInfo.CodecCapabilities c = MediaEncoderProbe.info(list, "c2.android.amrnb.encoder").getCapabilitiesForType("audio/3gpp");
      MediaCodecInfo.AudioCapabilities a = c.getAudioCapabilities();
      return "cadences " + Arrays.toString(a.getSupportedSampleRates()) + ", voies " + a.getMaxInputChannelCount() + ", débit " + a.getBitrateRange()
          + ", CBR " + c.getEncoderCapabilities().isBitrateModeSupported(MediaEncoderProbe.CBR) + ", VBR "
          + c.getEncoderCapabilities().isBitrateModeSupported(MediaEncoderProbe.VBR);
    });
    MediaCodecProbe.check("findEncoderForFormat", () -> "AMR NB " + list.findEncoderForFormat(narrow(12200)) + ", à 16000 Hz "
        + list.findEncoderForFormat(MediaFormat.createAudioFormat("audio/3gpp", 16000, 1)) + ", AMR WB "
        + list.findEncoderForFormat(MediaFormat.createAudioFormat("audio/amr-wb", 16000, 1)));
    MediaCodecProbe.check("createEncoderByType audio/amr-wb", () -> {
      MediaCodec.createEncoderByType("audio/amr-wb").release();
      return "créé";
    });
    for (int bitrate : new int[] {4750, 5150, 5900, 6700, 7400, 7950, 10200, 12200}) {
      MediaCodecProbe.check("encodé à " + bitrate + " bit/s, écrit en 3GPP, relu", () -> {
        MediaEncoderProbe.Encoded e = encode(bitrate);
        String path = Mp3Probe.DIRECTORY + "encode.3gp";
        MediaMuxer muxer = new MediaMuxer(path, 2 /* MUXER_OUTPUT_3GPP */);
        int track = muxer.addTrack(e.format);
        muxer.start();
        MediaCodec.BufferInfo info = new MediaCodec.BufferInfo();
        int frames = 0;
        boolean steady = true;
        for (int i = 0; i < e.units.size(); i++) {
          byte[] unit = e.units.get(i);
          steady &= e.times.get(i) == frames * 20000L;
          // As many frames as the encoder was given at once: one a sample in the file.
          for (int at = 0, size; at < unit.length; at += size, frames++) {
            size = SIZES[unit[at] >> 3 & 15];
            info.offset = 0;
            info.size = size;
            info.presentationTimeUs = frames * 20000L;
            info.flags = 0;
            muxer.writeSampleData(track, ByteBuffer.wrap(Arrays.copyOfRange(unit, at, at + size)), info);
          }
        }
        muxer.stop();
        muxer.release();
        long[] last = {0};
        return e.format.getString("mime") + " " + e.format.getInteger("sample-rate") + " Hz, " + e.units.size() + " unités, " + frames + " trames de type "
            + (e.units.get(0)[0] >> 3 & 15) + ", " + e.bytes() + " octets, temps réguliers " + steady + " ; " + MediaRecorderProbe.tracks(path) + ", "
            + MediaRecorderProbe.heard(path, 0, last, LEVEL);
      });
    }
  }

  /** The bytes of a frame of each type, its header with them. */
  private static final int[] SIZES = {13, 14, 16, 18, 20, 21, 27, 32, 6, 1, 1, 1, 1, 1, 1, 1};

  /** How far from the level given the sound that comes back may be, of 11585. */
  private static final int LEVEL = 1200;

  /**
   * MediaRecorder with the settings it has by default, in the process of platform-demo (e2e
   * process-media-recorder-amr): the microphone (a sine of 1000 Hz at half scale, AA_HOST_MICROPHONE), the default
   * format and encoder and nothing else, which is AMR NB in 3GPP; then .amr files, with limits of duration and size.
   * MediaPlayer plays each to its end.
   */
  public static final class Recorder {
    private Recorder() {}

    private static final int RAW_AMR = 3;

    public static Object run(Object app) {
      MediaRecorderProbe.context = (Context) app;
      ProcessLauncher.permissionFromProbe((String) Reflect.call(app, "getPackageName"), "android.permission.RECORD_AUDIO", true);
      new Thread(() -> {
        try {
          byDefault();
          files();
        } catch (Throwable t) {
          System.out.println("enregistreur : échec " + t);
          t.printStackTrace(System.out);
        }
        ProcessLauncher.endFromProbe();
      }, "sonde").start();
      return Boolean.FALSE;
    }

    private static MediaRecorder start(MediaRecorder r, int format, int encoder, String file) throws Exception {
      r.setAudioSource(MediaRecorderProbe.MIC);
      r.setOutputFormat(format);
      r.setAudioEncoder(encoder);
      r.setOutputFile(file);
      r.prepare();
      r.start();
      return r;
    }

    private static void byDefault() throws Exception {
      String file = MediaRecorderProbe.path("defaut.3gp");
      MediaRecorder r = start(MediaRecorderProbe.recorder(new MediaRecorderProbe.Infos()), 0, 0, file);
      int first = r.getMaxAmplitude();
      int[] loudest = {0};
      MediaRecorderProbe.await("le son à mi-échelle", () -> (loudest[0] = r.getMaxAmplitude()) > 16000);
      // The length of the recording, not a wait: a second and a half after the sound has come.
      Thread.sleep(1500);
      r.stop();
      r.release();
      MediaRecorderProbe.say("réglages par défaut : première amplitude " + first + ", puis " + (loudest[0] < 16800 ? "à mi-échelle" : "" + loudest[0])
          + " ; " + read(file, 1300, 60000) + " ; " + replay(file));
    }

    private static void files() throws Exception {
      MediaRecorderProbe.Infos infos = new MediaRecorderProbe.Infos();
      MediaRecorder r = MediaRecorderProbe.recorder(infos);
      r.setAudioSource(MediaRecorderProbe.MIC);
      r.setOutputFormat(RAW_AMR);
      r.setAudioEncoder(MediaRecorderProbe.AMR_NB);
      r.setMaxDuration(1000);
      String file = MediaRecorderProbe.path("voix.amr");
      r.setOutputFile(file);
      r.prepare();
      r.start();
      MediaRecorderProbe.await("la durée maximale", () -> infos.has(MediaRecorderProbe.MAX_DURATION));
      r.stop();
      MediaRecorderProbe.say("fichier .amr, une seconde au plus : " + frames(file) + " ; " + read(file, 800, 1200) + " ; " + replay(file));

      r.reset();
      r.setAudioSource(MediaRecorderProbe.MIC);
      r.setOutputFormat(RAW_AMR);
      r.setAudioEncoder(MediaRecorderProbe.AMR_NB);
      r.setAudioEncodingBitRate(4750);
      r.setMaxFileSize(1100);  // 1024 and less are refused
      r.setOutputFile(file);
      r.prepare();
      r.start();
      MediaRecorderProbe.await("la taille maximale", () -> infos.has(MediaRecorderProbe.MAX_FILESIZE));
      r.stop();
      long size = new File(file).length();
      MediaRecorderProbe.say("fichier .amr à 4750 bit/s, 1100 octets au plus : " + (size <= 1100 && size > 1000 ? "tenue" : size + " octets") + ", "
          + frames(file) + " ; " + read(file, 1500, 1700) + " ; " + replay(file));

      r.reset();
      r.setAudioSource(MediaRecorderProbe.MIC);
      r.setOutputFormat(4 /* AMR_WB */);
      r.setAudioEncoder(MediaRecorderProbe.AMR_WB);
      r.setOutputFile(MediaRecorderProbe.path("large.awb"));
      r.prepare();
      MediaRecorderProbe.say("fichier AMR WB : start " + MediaRecorderProbe.attempt(r::start));
      r.release();
    }

    /** The magic of a .amr file, and the types of the frames that fill it. */
    private static String frames(String file) throws Exception {
      byte[] b = MediaExtractorProbe.readAll(file);
      boolean magic = new String(b, 0, 6, "US-ASCII").equals("#!AMR\n");
      java.util.TreeSet<Integer> types = new java.util.TreeSet<>();
      int at = 6;
      while (at < b.length) {
        types.add(b[at] >> 3 & 15);
        at += SIZES[b[at] >> 3 & 15];
      }
      return "tête " + magic + ", trames de type " + types + ", entières " + (at == b.length);
    }

    private static String read(String file, int least, int most) throws Exception {
      long[] last = {0};
      String heard = MediaRecorderProbe.heard(file, 0, last, LEVEL);
      return MediaRecorderProbe.tracks(file) + ", " + heard + ", durée " + (last[0] >= least * 1000L && last[0] <= most * 1000L ? "tenue" : last[0] + " µs");
    }

    /** MediaPlayer to the end of the file. */
    private static String replay(String file) throws Exception {
      MediaPlayer player = new MediaPlayer();
      AtomicBoolean ended = new AtomicBoolean();
      int[] error = {0};
      try {
        player.setOnCompletionListener(p -> ended.set(true));
        player.setOnErrorListener((p, what, extra) -> {
          error[0] = extra;
          return false;
        });
        player.setDataSource(file);
        player.prepare();
        player.start();
        MediaRecorderProbe.await("la fin de la lecture", ended::get);
        int at = player.getCurrentPosition(), length = player.getDuration();
        return "rejoué jusqu'au bout " + (error[0] == 0 && Math.abs(at - length) <= 100 ? "oui" : at + " ms sur " + length + ", erreur " + error[0]);
      } finally {
        player.release();
      }
    }
  }
}
