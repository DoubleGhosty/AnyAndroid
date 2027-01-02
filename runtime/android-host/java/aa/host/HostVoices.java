package aa.host;

/**
 * The voices of the PC (runtime/framework-bridge/host_voices.h): what the speech engine of the device reads a text with. Nothing
 * is played: an utterance comes back as a WAV file, and Android plays it.
 */
public final class HostVoices {
  /** What {@link #synthesize} answers. */
  public static final int DONE = 0, CANCELLED = 1, FAILED = 2, NO_SUCH_VOICE = 3, UNSUPPORTED = 4;

  /** The limits of Windows; 1 is the voice's own. */
  public static final double MIN_RATE = 0.5, MAX_RATE = 6, MIN_PITCH = 0, MAX_PITCH = 2;

  public static final class Voice {
    /** For {@link #synthesize}. */
    public final String id;
    public final String name;
    /** BCP 47. */
    public final String language;
    public final boolean female, isDefault;

    Voice(String id, String name, String language, boolean female, boolean isDefault) {
      this.id = id;
      this.name = name;
      this.language = language;
      this.female = female;
      this.isDefault = isDefault;
    }
  }

  public static final class Speech {
    public int status;
    /** A whole RIFF file. */
    public byte[] wav;
    /** For each word: when it starts, in units of 100 ns, and its first character and the one after its last. */
    public long[] words;
    /** Of a failure, or null. */
    public String why;
  }

  private HostVoices() {}

  /** Those of now: one can be installed in Windows or removed. */
  public static Voice[] list() {
    String[] flat = nativeList();
    Voice[] out = new Voice[flat.length / 5];
    for (int i = 0; i < out.length; i++) {
      out[i] = new Voice(flat[5 * i], flat[5 * i + 1], flat[5 * i + 2], flat[5 * i + 3].equals("1"), flat[5 * i + 4].equals("1"));
    }
    return out;
  }

  /** Returns when the whole text is said, or soon after {@link #cancel}; `number`, from 1, grows from one to the next. */
  public static Speech synthesize(int number, String text, String voice, double rate, double pitch) {
    Object[] out = new Object[3];
    Speech speech = new Speech();
    speech.status = nativeSynthesize(number, text, voice, rate, pitch, out);
    speech.wav = (byte[]) out[0];
    speech.words = (long[]) out[1];
    speech.why = (String) out[2];
    return speech;
  }

  /** Stops that one and those before it, even if it has not started. */
  public static void cancel(int number) {
    nativeCancel(number);
  }

  private static native String[] nativeList();

  private static native int nativeSynthesize(int number, String text, String voice, double rate, double pitch, Object[] out);

  private static native void nativeCancel(int number);
}
