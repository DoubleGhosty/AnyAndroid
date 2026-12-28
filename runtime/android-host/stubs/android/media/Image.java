package android.media;

import android.graphics.Rect;
import android.hardware.HardwareBuffer;
import android.hardware.SyncFence;
import java.io.IOException;
import java.nio.ByteBuffer;

// Declaration of the framework class for javac only (see ../../../README.md).
public abstract class Image implements AutoCloseable {
  public abstract static class Plane {
    public abstract int getRowStride();

    public abstract int getPixelStride();

    public abstract ByteBuffer getBuffer();
  }

  public abstract int getFormat();

  public abstract int getWidth();

  public abstract int getHeight();

  public abstract long getTimestamp();

  public abstract int getTransform();

  public abstract int getScalingMode();

  public abstract Plane[] getPlanes();

  public int getPlaneCount() {
    throw new RuntimeException("stub");
  }

  public Rect getCropRect() {
    throw new RuntimeException("stub");
  }

  public int getDataSpace() {
    throw new RuntimeException("stub");
  }

  public void setDataSpace(int dataSpace) {
    throw new RuntimeException("stub");
  }

  public void setTimestamp(long timestamp) {
    throw new RuntimeException("stub");
  }

  public void setCropRect(Rect cropRect) {
    throw new RuntimeException("stub");
  }

  public HardwareBuffer getHardwareBuffer() {
    throw new RuntimeException("stub");
  }

  public SyncFence getFence() throws IOException {
    throw new RuntimeException("stub");
  }

  public void setFence(SyncFence fence) throws IOException {
    throw new RuntimeException("stub");
  }

  public boolean isAttachable() {
    throw new RuntimeException("stub");
  }

  @Override
  public abstract void close();
}
