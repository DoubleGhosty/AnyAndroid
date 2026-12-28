package android.view;

import android.graphics.Canvas;
import android.graphics.Rect;
import android.graphics.SurfaceTexture;

public class Surface {
  public Surface() {
    throw new RuntimeException("stub");
  }

  public Surface(SurfaceTexture surfaceTexture) {
    throw new RuntimeException("stub");
  }

  public Surface(SurfaceControl from) {
    throw new RuntimeException("stub");
  }

  public void copyFrom(SurfaceControl other) {
    throw new RuntimeException("stub");
  }

  public void destroy() {
    throw new RuntimeException("stub");
  }

  public void allocateBuffers() {
    throw new RuntimeException("stub");
  }

  public void setProducerThrottlingEnabled(boolean enabled) {
    throw new RuntimeException("stub");
  }

  public boolean isProducerThrottlingEnabled() {
    throw new RuntimeException("stub");
  }

  public void setSharedBufferModeEnabled(boolean enabled) {
    throw new RuntimeException("stub");
  }

  public void setAutoRefreshEnabled(boolean enabled) {
    throw new RuntimeException("stub");
  }

  public boolean isValid() {
    throw new RuntimeException("stub");
  }

  public Canvas lockCanvas(Rect inOutDirty) {
    throw new RuntimeException("stub");
  }

  public void unlockCanvasAndPost(Canvas canvas) {
    throw new RuntimeException("stub");
  }

  public void setFrameRate(float frameRate, int compatibility) {
    throw new RuntimeException("stub");
  }

  public void setFrameRate(float frameRate, int compatibility, int changeFrameRateStrategy) {
    throw new RuntimeException("stub");
  }

  public void setScalingMode(int scalingMode) {
    throw new RuntimeException("stub");
  }

  public boolean isConsumerRunningBehind() {
    throw new RuntimeException("stub");
  }

  public void release() {
    throw new RuntimeException("stub");
  }
}
