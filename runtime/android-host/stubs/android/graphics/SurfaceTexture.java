package android.graphics;

import android.os.Handler;

// Declaration of the framework class for javac only (see ../../../README.md).
public class SurfaceTexture {
  public interface OnFrameAvailableListener {
    void onFrameAvailable(SurfaceTexture surfaceTexture);
  }

  public SurfaceTexture(int texName) {
    throw new RuntimeException("stub");
  }

  public SurfaceTexture(boolean singleBufferMode) {
    throw new RuntimeException("stub");
  }

  public void setOnFrameAvailableListener(OnFrameAvailableListener listener, Handler handler) {
    throw new RuntimeException("stub");
  }

  public void setDefaultBufferSize(int width, int height) {
    throw new RuntimeException("stub");
  }

  public void updateTexImage() {
    throw new RuntimeException("stub");
  }

  public void releaseTexImage() {
    throw new RuntimeException("stub");
  }

  public void detachFromGLContext() {
    throw new RuntimeException("stub");
  }

  public void attachToGLContext(int texName) {
    throw new RuntimeException("stub");
  }

  public void getTransformMatrix(float[] mtx) {
    throw new RuntimeException("stub");
  }

  public long getTimestamp() {
    throw new RuntimeException("stub");
  }

  public int getDataSpace() {
    throw new RuntimeException("stub");
  }

  public void release() {
    throw new RuntimeException("stub");
  }

  public boolean isReleased() {
    throw new RuntimeException("stub");
  }
}
