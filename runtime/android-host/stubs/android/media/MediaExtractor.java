package android.media;

import java.io.FileDescriptor;
import java.io.IOException;
import java.nio.ByteBuffer;

public final class MediaExtractor {
  public MediaExtractor() {}

  public final void setDataSource(String path) throws IOException {
    throw new RuntimeException("stub");
  }

  public final void setDataSource(FileDescriptor fd) throws IOException {
    throw new RuntimeException("stub");
  }

  public final native void setDataSource(FileDescriptor fd, long offset, long length) throws IOException;

  public final native void setDataSource(MediaDataSource dataSource) throws IOException;

  public final native void release();

  public final native int getTrackCount();

  public MediaFormat getTrackFormat(int index) {
    throw new RuntimeException("stub");
  }

  public native void selectTrack(int index);

  public native void unselectTrack(int index);

  public native void seekTo(long timeUs, int mode);

  public native boolean advance();

  public native int readSampleData(ByteBuffer byteBuf, int offset);

  public native int getSampleTrackIndex();

  public native long getSampleTime();

  public native long getSampleSize();

  public native int getSampleFlags();

  public native long getCachedDuration();

  public native boolean hasCacheReachedEndOfStream();

  public android.os.PersistableBundle getMetrics() {
    throw new RuntimeException("stub");
  }
}
