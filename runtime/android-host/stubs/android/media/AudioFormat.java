package android.media;

public final class AudioFormat {
  public static final int ENCODING_PCM_16BIT = integer();
  public static final int ENCODING_PCM_8BIT = integer();
  public static final int ENCODING_PCM_FLOAT = integer();

  /** Not a constant javac could copy into the host code. */
  private static int integer() {
    throw new RuntimeException("stub");
  }

  public static class Builder {
    public Builder() {}

    public AudioFormat build() {
      throw new RuntimeException("stub");
    }

    public Builder setChannelIndexMask(int channelIndexMask) {
      throw new RuntimeException("stub");
    }

    public Builder setChannelMask(int channelMask) {
      throw new RuntimeException("stub");
    }

    public Builder setEncoding(int encoding) {
      throw new RuntimeException("stub");
    }

    public Builder setSampleRate(int sampleRate) {
      throw new RuntimeException("stub");
    }
  }

  public static final int CHANNEL_IN_MONO = integer();
}
