package android.media;

import android.os.Handler;
import android.view.Surface;

public class ImageWriter implements AutoCloseable {
  public interface OnImageReleasedListener {
    void onImageReleased(ImageWriter writer);
  }

  public static final class Builder {
    public Builder(Surface surface) {
      throw new RuntimeException("stub");
    }

    public Builder setWidthAndHeight(int width, int height) {
      throw new RuntimeException("stub");
    }

    public Builder setMaxImages(int maxImages) {
      throw new RuntimeException("stub");
    }

    public Builder setImageFormat(int imageFormat) {
      throw new RuntimeException("stub");
    }

    public Builder setHardwareBufferFormat(int hardwareBufferFormat) {
      throw new RuntimeException("stub");
    }

    public Builder setDataSpace(int dataSpace) {
      throw new RuntimeException("stub");
    }

    public Builder setUsage(long usage) {
      throw new RuntimeException("stub");
    }

    public ImageWriter build() {
      throw new RuntimeException("stub");
    }
  }

  ImageWriter() {
    throw new RuntimeException("stub");
  }

  public static ImageWriter newInstance(Surface surface, int maxImages) {
    throw new RuntimeException("stub");
  }

  public static ImageWriter newInstance(Surface surface, int maxImages, int format) {
    throw new RuntimeException("stub");
  }

  public static ImageWriter newInstance(Surface surface, int maxImages, int format, int width, int height) {
    throw new RuntimeException("stub");
  }

  public int getWidth() {
    throw new RuntimeException("stub");
  }

  public int getHeight() {
    throw new RuntimeException("stub");
  }

  public int getMaxImages() {
    throw new RuntimeException("stub");
  }

  public int getFormat() {
    throw new RuntimeException("stub");
  }

  public int getHardwareBufferFormat() {
    throw new RuntimeException("stub");
  }

  public int getDataSpace() {
    throw new RuntimeException("stub");
  }

  public long getUsage() {
    throw new RuntimeException("stub");
  }

  public Image dequeueInputImage() {
    throw new RuntimeException("stub");
  }

  public void queueInputImage(Image image) {
    throw new RuntimeException("stub");
  }

  public void setOnImageReleasedListener(OnImageReleasedListener listener, Handler handler) {
    throw new RuntimeException("stub");
  }

  @Override
  public void close() {
    throw new RuntimeException("stub");
  }
}
