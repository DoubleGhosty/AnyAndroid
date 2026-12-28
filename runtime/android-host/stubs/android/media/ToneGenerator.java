package android.media;

// Declaration of the framework class for javac only (see ../../../README.md).
public class ToneGenerator {
  public ToneGenerator(int streamType, int volume) {
    throw new RuntimeException("stub");
  }

  public native boolean startTone(int toneType, int durationMs);

  public boolean startTone(int toneType) {
    throw new RuntimeException("stub");
  }

  public native void stopTone();

  public native void release();

  public native final int getAudioSessionId();
}
