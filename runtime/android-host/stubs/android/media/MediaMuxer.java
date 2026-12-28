package android.media;

import java.io.FileDescriptor;
import java.io.IOException;
import java.nio.ByteBuffer;

// Declaration of the framework class for javac only (see ../../../README.md).
public final class MediaMuxer {
  public MediaMuxer(String path, int format) throws IOException {
    throw new RuntimeException("stub");
  }

  public MediaMuxer(FileDescriptor fd, int format) throws IOException {
    throw new RuntimeException("stub");
  }

  public void setOrientationHint(int degrees) {
    throw new RuntimeException("stub");
  }

  public void setLocation(float latitude, float longitude) {
    throw new RuntimeException("stub");
  }

  public void start() {
    throw new RuntimeException("stub");
  }

  public void stop() {
    throw new RuntimeException("stub");
  }

  public int addTrack(MediaFormat format) {
    throw new RuntimeException("stub");
  }

  public void writeSampleData(int trackIndex, ByteBuffer byteBuf, MediaCodec.BufferInfo bufferInfo) {
    throw new RuntimeException("stub");
  }

  public void release() {
    throw new RuntimeException("stub");
  }
}
