package aa.host;

import android.graphics.Canvas;
import android.graphics.Paint;
import android.hardware.HardwareBuffer;
import android.media.Image;
import android.media.ImageReader;
import android.os.Handler;
import android.os.HandlerThread;
import android.view.Surface;
import java.nio.ByteBuffer;
import java.nio.ByteOrder;

/**
 * android.media.ImageReader (e2e host-image-reader): pictures drawn by a Canvas into its Surface, four quadrants each,
 * read back plane by plane in the formats an application asks for; the images waiting, the limit on those acquired, the
 * listener, an image detached, and what a closed image or a closed reader answers.
 */
public final class ImageReaderProbe {
  private ImageReaderProbe() {}

  // ImageFormat, PixelFormat and HardwareBuffer.
  private static final int RGBA_8888 = 1, RGB_565 = 4, NV21 = 0x11, PRIVATE = 0x22, YUV_420_888 = 0x23, YV12 = 0x32315659;
  private static final long CPU_READ_OFTEN = 3, CPU_WRITE_OFTEN = 0x30, GPU_SAMPLED = 0x100;
  private static final int WIDTH = 64, HEIGHT = 48;
  private static final int[] COLORS = {0xFFFF0000, 0xFF00FF00, 0xFF0000FF, 0xFFFFFFFF};

  private static int told;

  public static void main(String[] args) throws Exception {
    HandlerThread thread = new HandlerThread("images");
    thread.start();
    Handler handler = new Handler(thread.getLooper());

    MediaCodecProbe.check("RGBA_8888", () -> one(RGBA_8888, handler));
    MediaCodecProbe.check("RGB_565", () -> one(RGB_565, handler));
    MediaCodecProbe.check("YUV_420_888", () -> one(YUV_420_888, handler));
    MediaCodecProbe.check("YV12", () -> one(YV12, handler));
    MediaCodecProbe.check("PRIVATE", () -> one(PRIVATE, handler));
    MediaCodecProbe.check("format et espace de couleurs du constructeur", () -> {
      try (ImageReader reader = new ImageReader.Builder(WIDTH, HEIGHT).setMaxImages(1).setDefaultHardwareBufferFormat(YUV_420_888)
              .setDefaultDataSpace(0x08C20000).build()) {
        draw(reader.getSurface(), 0);
        try (Image image = reader.acquireNextImage()) {
          return "format " + hex(reader.getImageFormat()) + ", image " + hex(image.getFormat()) + ", espace " + hex(image.getDataSpace());
        }
      }
    });
    MediaCodecProbe.check("images en attente", () -> {
      try (ImageReader reader = ImageReader.newInstance(WIDTH, HEIGHT, RGBA_8888, 3)) {
        String none = "vide " + reader.acquireNextImage() + " et " + reader.acquireLatestImage();
        for (int first = 0; first < 3; ++first) draw(reader.getSurface(), first);
        String next, latest;
        try (Image image = reader.acquireNextImage()) {
          next = corner(image);
        }
        try (Image image = reader.acquireLatestImage()) {
          latest = corner(image);
        }
        return none + " ; suivante " + next + ", dernière " + latest + ", puis " + reader.acquireNextImage();
      }
    });
    MediaCodecProbe.check("deux images au plus", () -> {
      try (ImageReader reader = ImageReader.newInstance(WIDTH, HEIGHT, RGBA_8888, 2)) {
        draw(reader.getSurface(), 0);
        draw(reader.getSurface(), 1);
        Image first = reader.acquireNextImage();
        Image second = reader.acquireNextImage();
        String third = MediaCodecProbe.thrown(() -> reader.acquireNextImage());
        first.close();
        first.close();
        draw(reader.getSurface(), 2);
        Image fourth = reader.acquireNextImage();
        return corner(second) + " ; troisième : " + third + " ; une fermée, " + corner(fourth);
      }
    });
    MediaCodecProbe.check("écrire dans une image", () -> {
      try (ImageReader reader = ImageReader.newInstance(WIDTH, HEIGHT, RGBA_8888, 1, CPU_READ_OFTEN | CPU_WRITE_OFTEN)) {
        draw(reader.getSurface(), 0);
        try (Image image = reader.acquireNextImage()) {
          image.getPlanes()[0].getBuffer().putInt(0, 0x04030201);
          return corner(image) + " puis " + hex(image.getPlanes()[0].getBuffer().getInt(0));
        }
      }
    });
    MediaCodecProbe.check("image détachée", () -> {
      try (ImageReader reader = ImageReader.newInstance(WIDTH, HEIGHT, RGBA_8888, 1)) {
        draw(reader.getSurface(), 0);
        Image image = reader.acquireNextImage();
        boolean before = image.isAttachable();
        reader.detachImage(image);
        String out = before + " puis " + image.isAttachable() + ", largeur " + image.getWidth();
        draw(reader.getSurface(), 1);
        out += ", compte encore : " + MediaCodecProbe.thrown(() -> reader.acquireNextImage());
        image.close();
        try (Image next = reader.acquireNextImage()) {
          reader.discardFreeBuffers();
          return out + ", fermée : " + corner(next);
        }
      }
    });
    MediaCodecProbe.check("image fermée", () -> {
      try (ImageReader reader = ImageReader.newInstance(WIDTH, HEIGHT, RGBA_8888, 1)) {
        draw(reader.getSurface(), 0);
        Image image = reader.acquireNextImage();
        Image.Plane plane = image.getPlanes()[0];
        ByteBuffer kept = plane.getBuffer();
        image.close();
        return MediaCodecProbe.thrown(() -> image.getWidth()) + " ; plan : " + MediaCodecProbe.thrown(() -> plane.getBuffer())
            + " ; octets gardés : " + MediaCodecProbe.thrown(() -> kept.get(0));
      }
    });
    MediaCodecProbe.check("lecteur fermé", () -> {
      ImageReader reader = ImageReader.newInstance(WIDTH, HEIGHT, RGBA_8888, 2);
      Surface surface = reader.getSurface();
      draw(surface, 0);
      Image image = reader.acquireNextImage();
      reader.close();
      reader.close();
      return "image : " + MediaCodecProbe.thrown(() -> image.getWidth()) + " ; suivante " + reader.acquireNextImage() + " ; surface valide "
          + surface.isValid() + " ; détacher : " + MediaCodecProbe.thrown(() -> {
            reader.discardFreeBuffers();
            return "";
          });
    });
    MediaCodecProbe.check("arguments refusés", () ->
        MediaCodecProbe.thrown(() -> ImageReader.newInstance(0, 1, RGBA_8888, 1)) + " ; "
            + MediaCodecProbe.thrown(() -> ImageReader.newInstance(1, 1, RGBA_8888, 0)) + " ; "
            + MediaCodecProbe.thrown(() -> ImageReader.newInstance(2, 2, NV21, 1)));
    thread.quitSafely();
  }

  /** One picture through a reader of that format, and all that its image says. */
  private static String one(int format, Handler handler) throws Exception {
    long usage = format == PRIVATE ? GPU_SAMPLED : CPU_READ_OFTEN;
    try (ImageReader reader = ImageReader.newInstance(WIDTH, HEIGHT, format, 2, usage)) {
      Object lock = new Object();
      told = 0;
      reader.setOnImageAvailableListener(r -> {
        synchronized (lock) {
          told += r == reader ? 1 : 100;
          lock.notifyAll();
        }
      }, handler);
      draw(reader.getSurface(), 0);
      synchronized (lock) {
        for (int i = 0; told == 0 && i < 100; ++i) lock.wait(100);
      }
      StringBuilder out = new StringBuilder("prévenu " + told);
      try (Image image = reader.acquireNextImage()) {
        out.append(", ").append(image.getWidth()).append('x').append(image.getHeight()).append(", format ").append(hex(image.getFormat()));
        out.append(", espace ").append(hex(image.getDataSpace())).append(", daté ").append(image.getTimestamp() > 0);
        out.append(", cadre ").append(image.getCropRect()).append(", ").append(image.getPlaneCount()).append(" plan(s)");
        for (Image.Plane plane : image.getPlanes()) {
          ByteBuffer b = plane.getBuffer();
          out.append(" [").append(plane.getPixelStride()).append('/').append(plane.getRowStride()).append(", ").append(b.capacity());
          out.append(b.isDirect() && b.order() == ByteOrder.nativeOrder() ? " octets :" : " octets (?) :");
          boolean chroma = plane != image.getPlanes()[0];
          for (int q = 0; q < 4; ++q) {
            int x = (q % 2 == 0 ? WIDTH / 4 : WIDTH * 3 / 4) / (chroma ? 2 : 1), y = (q < 2 ? HEIGHT / 4 : HEIGHT * 3 / 4) / (chroma ? 2 : 1);
            int at = y * plane.getRowStride() + x * plane.getPixelStride();
            out.append(' ');
            int bytes = format == RGBA_8888 ? 4 : format == RGB_565 ? 2 : 1;
            for (int i = 0; i < bytes; ++i) out.append(String.format("%02x", b.get(at + i)));
          }
          out.append(']');
        }
        try (HardwareBuffer buffer = image.getHardwareBuffer()) {
          out.append(", tampon ").append(buffer.getWidth()).append('x').append(buffer.getHeight()).append(" format ").append(hex(buffer.getFormat()));
        }
      }
      return out.toString();
    }
  }

  /** Four quadrants of the colours, from the one given on. */
  private static void draw(Surface surface, int first) {
    Canvas canvas = surface.lockCanvas(null);
    Paint paint = new Paint();
    for (int q = 0; q < 4; ++q) {
      paint.setColor(COLORS[(first + q) % 4]);
      float left = q % 2 * WIDTH / 2, top = q / 2 * HEIGHT / 2;
      canvas.drawRect(left, top, left + WIDTH / 2, top + HEIGHT / 2, paint);
    }
    surface.unlockCanvasAndPost(canvas);
  }

  /** The bytes R, G, B and A of its first pixel. */
  private static String corner(Image image) {
    ByteBuffer b = image.getPlanes()[0].getBuffer();
    return String.format("%02x%02x%02x%02x", b.get(0), b.get(1), b.get(2), b.get(3));
  }

  private static String hex(int value) {
    return "0x" + Integer.toHexString(value);
  }
}
