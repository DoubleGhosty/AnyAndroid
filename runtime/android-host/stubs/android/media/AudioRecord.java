package android.media;

// Declaration of the framework class for javac only (see runtime/android-host/README.md).
public class AudioRecord {
  public static final int RECORDSTATE_RECORDING = integer();

  /** Not a constant javac could copy into the host code. */
  private static int integer() {
    throw new RuntimeException("stub");
  }

  public static int getMinBufferSize(int sampleRateInHz, int channelConfig, int audioFormat) {
    throw new RuntimeException("stub");
  }

  public void startRecording() throws IllegalStateException {
    throw new RuntimeException("stub");
  }

  public int getRecordingState() {
    throw new RuntimeException("stub");
  }

  public int read(short[] audioData, int offsetInShorts, int sizeInShorts) {
    throw new RuntimeException("stub");
  }

  public void release() {
    throw new RuntimeException("stub");
  }

  public static class Builder {
    public Builder() {}

    public Builder setContext(android.content.Context context) {
      throw new RuntimeException("stub");
    }

    public Builder setAudioSource(int source) {
      throw new RuntimeException("stub");
    }

    public Builder setAudioFormat(AudioFormat format) {
      throw new RuntimeException("stub");
    }

    public Builder setBufferSizeInBytes(int bufferSizeInBytes) {
      throw new RuntimeException("stub");
    }

    public AudioRecord build() throws UnsupportedOperationException {
      throw new RuntimeException("stub");
    }
  }
}
