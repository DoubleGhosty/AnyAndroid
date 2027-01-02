package aa.host;

/**
 * The recognizers of the PC (runtime/framework-bridge/host_recognizers.h): what the recognition service of the device
 * understands speech with. They listen to nothing by themselves: the service hands them the sound, 16-bit mono.
 */
public final class HostRecognizers {
  /** What {@link Session#next} answers. */
  public static final int NOTHING = 0, SOUND_START = 1, SOUND_END = 2, HYPOTHESIS = 3, RESULT = 4, NO_MATCH = 5,
      STREAM_END = 6, FAILED = 7;

  /** Why there is no session: see {@link StartException}. */
  public static final int NO_SUCH_LANGUAGE = -1, UNAVAILABLE = -2, START_FAILED = -3;

  public static final class Language {
    /** BCP 47. */
    public final String tag;
    /** One of the PC's default recognizer. */
    public final boolean isDefault;

    Language(String tag, boolean isDefault) {
      this.tag = tag;
      this.isDefault = isDefault;
    }
  }

  public static final class StartException extends Exception {
    public final int status;

    StartException(int status, String why) {
      super(why);
      this.status = status;
    }
  }

  public static final class Event {
    public int kind;
    /** Of {@link #HYPOTHESIS} (one) and {@link #RESULT}, the surest first. */
    public String[] texts;
    /** As many, from 0 to 1, or -1 when the recognizer does not say. */
    public float[] confidences;
    /** Of {@link #FAILED}, for the log. */
    public String why;
  }

  /** One sentence. Any thread may call any of these, except that nothing may follow {@link #close}. */
  public static final class Session implements AutoCloseable {
    private final int number;

    Session(int number) {
      this.number = number;
    }

    public void write(short[] samples, int count) {
      nativeWrite(number, samples, count);
    }

    /** No more sound: what was heard is still recognized. */
    public void end() {
      nativeEnd(number);
    }

    /** Ends {@link #next} in another thread. */
    public void cancel() {
      nativeCancel(number);
    }

    public Event next(int timeoutMs) {
      Object[] out = new Object[3];
      Event event = new Event();
      event.kind = nativeNext(number, timeoutMs, out);
      event.texts = (String[]) out[0];
      event.confidences = (float[]) out[1];
      event.why = (String) out[2];
      return event;
    }

    @Override
    public void close() {
      nativeRelease(number);
    }
  }

  private HostRecognizers() {}

  /** Those of now, the default recognizer's first: one can be installed in Windows or removed. */
  public static Language[] list() {
    String[] flat = nativeList();
    Language[] out = new Language[flat.length / 2];
    for (int i = 0; i < out.length; i++) out[i] = new Language(flat[2 * i], flat[2 * i + 1].equals("1"));
    return out;
  }

  /** `language` is one of {@link #list}. May take a second: the recognizer loads its models. */
  public static Session start(String language, int sampleRate, boolean hypotheses, int maxResults) throws StartException {
    Object[] out = new Object[1];
    int number = nativeStart(language, sampleRate, hypotheses, maxResults, out);
    if (number <= 0) throw new StartException(number, (String) out[0]);
    return new Session(number);
  }

  private static native String[] nativeList();

  private static native int nativeStart(String language, int sampleRate, boolean hypotheses, int maxResults, Object[] out);

  private static native void nativeWrite(int number, short[] samples, int count);

  private static native void nativeEnd(int number);

  private static native void nativeCancel(int number);

  private static native int nativeNext(int number, int timeoutMs, Object[] out);

  private static native void nativeRelease(int number);
}
