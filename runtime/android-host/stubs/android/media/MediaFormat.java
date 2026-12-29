package android.media;

import java.nio.ByteBuffer;

public final class MediaFormat {
  public static final MediaFormat createAudioFormat(String mime, int sampleRate, int channelCount) {
    throw new RuntimeException("stub");
  }

  public static final MediaFormat createVideoFormat(String mime, int width, int height) {
    throw new RuntimeException("stub");
  }

  public final boolean containsKey(String name) {
    throw new RuntimeException("stub");
  }

  public final int getInteger(String name) {
    throw new RuntimeException("stub");
  }

  public final long getLong(String name) {
    throw new RuntimeException("stub");
  }

  public final ByteBuffer getByteBuffer(String name) {
    throw new RuntimeException("stub");
  }

  public final int getValueTypeForKey(String name) {
    throw new RuntimeException("stub");
  }

  public final java.util.Set<String> getKeys() {
    throw new RuntimeException("stub");
  }

  public final String getString(String name) {
    throw new RuntimeException("stub");
  }

  public final void setInteger(String name, int value) {
    throw new RuntimeException("stub");
  }

  public final void setLong(String name, long value) {
    throw new RuntimeException("stub");
  }

  public final void setFloat(String name, float value) {
    throw new RuntimeException("stub");
  }

  public final void setByteBuffer(String name, ByteBuffer bytes) {
    throw new RuntimeException("stub");
  }
}
