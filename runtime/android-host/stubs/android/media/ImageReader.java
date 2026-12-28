package android.media;

import android.os.Handler;
import android.view.Surface;

// Declaration of the framework class for javac only (see ../../../README.md).
public class ImageReader implements AutoCloseable {
  public interface OnImageAvailableListener {
    void onImageAvailable(ImageReader reader);
  }

  public static final class Builder {
    public Builder(int width, int height) {
      throw new RuntimeException("stub");
    }

    public Builder setMaxImages(int maxImages) {
      throw new RuntimeException("stub");
    }

    public Builder setDefaultHardwareBufferFormat(int hardwareBufferFormat) {
      throw new RuntimeException("stub");
    }

    public Builder setDefaultDataSpace(int dataSpace) {
      throw new RuntimeException("stub");
    }

    public ImageReader build() {
      throw new RuntimeException("stub");
    }
  }

  ImageReader() {
    throw new RuntimeException("stub");
  }

  public static ImageReader newInstance(int width, int height, int format, int maxImages) {
    throw new RuntimeException("stub");
  }

  public static ImageReader newInstance(int width, int height, int format, int maxImages, long usage) {
    throw new RuntimeException("stub");
  }

  public int getWidth() {
    throw new RuntimeException("stub");
  }

  public int getHeight() {
    throw new RuntimeException("stub");
  }

  public int getImageFormat() {
    throw new RuntimeException("stub");
  }

  public int getHardwareBufferFormat() {
    throw new RuntimeException("stub");
  }

  public int getDataSpace() {
    throw new RuntimeException("stub");
  }

  public int getMaxImages() {
    throw new RuntimeException("stub");
  }

  public Surface getSurface() {
    throw new RuntimeException("stub");
  }

  public Image acquireNextImage() {
    throw new RuntimeException("stub");
  }

  public Image acquireLatestImage() {
    throw new RuntimeException("stub");
  }

  public void detachImage(Image image) {
    throw new RuntimeException("stub");
  }

  public void discardFreeBuffers() {
    throw new RuntimeException("stub");
  }

  public void setOnImageAvailableListener(OnImageAvailableListener listener, Handler handler) {
    throw new RuntimeException("stub");
  }

  @Override
  public void close() {
    throw new RuntimeException("stub");
  }
}
