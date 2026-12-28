package android.media;

import android.graphics.Bitmap;
import java.io.FileDescriptor;
import java.io.IOException;
import java.util.List;

// Declaration of the framework class for javac only (see ../../../README.md).
public class MediaMetadataRetriever implements AutoCloseable {
  public static final class BitmapParams {
    public BitmapParams() {
      throw new RuntimeException("stub");
    }

    public void setPreferredConfig(Bitmap.Config config) {
      throw new RuntimeException("stub");
    }

    public Bitmap.Config getActualConfig() {
      throw new RuntimeException("stub");
    }
  }

  public MediaMetadataRetriever() {
    throw new RuntimeException("stub");
  }

  public void setDataSource(String path) throws IllegalArgumentException {
    throw new RuntimeException("stub");
  }

  public void setDataSource(FileDescriptor fd, long offset, long length) throws IllegalArgumentException {
    throw new RuntimeException("stub");
  }

  public void setDataSource(MediaDataSource dataSource) throws IllegalArgumentException {
    throw new RuntimeException("stub");
  }

  public String extractMetadata(int keyCode) {
    throw new RuntimeException("stub");
  }

  public byte[] getEmbeddedPicture() {
    throw new RuntimeException("stub");
  }

  public Bitmap getFrameAtTime() {
    throw new RuntimeException("stub");
  }

  public Bitmap getFrameAtTime(long timeUs, int option) {
    throw new RuntimeException("stub");
  }

  public Bitmap getFrameAtTime(long timeUs, int option, BitmapParams params) {
    throw new RuntimeException("stub");
  }

  public Bitmap getScaledFrameAtTime(long timeUs, int option, int dstWidth, int dstHeight) {
    throw new RuntimeException("stub");
  }

  public Bitmap getFrameAtIndex(int frameIndex) {
    throw new RuntimeException("stub");
  }

  public List<Bitmap> getFramesAtIndex(int frameIndex, int numFrames) {
    throw new RuntimeException("stub");
  }

  public Bitmap getImageAtIndex(int imageIndex) {
    throw new RuntimeException("stub");
  }

  public void release() throws IOException {
    throw new RuntimeException("stub");
  }

  @Override
  public void close() throws IOException {
    throw new RuntimeException("stub");
  }
}
