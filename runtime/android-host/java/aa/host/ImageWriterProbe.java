package aa.host;

import android.graphics.Rect;
import android.hardware.HardwareBuffer;
import android.hardware.SyncFence;
import android.media.Image;
import android.media.ImageReader;
import android.media.ImageWriter;
import android.os.Handler;
import android.os.HandlerThread;
import android.view.Surface;
import java.nio.ByteBuffer;

/**
 * android.media.ImageWriter (e2e host-image-writer): images filled by the application and read by an ImageReader, byte
 * for byte and in the same buffer when their formats agree; an image passed on from one reader to another; the time,
 * the crop and the colour space that go with one; the free places, what the listener is told, and a reader gone.
 */
public final class ImageWriterProbe {
  private ImageWriterProbe() {}

  private static final int RGBA_8888 = 1, RGB_565 = 4, PRIVATE = 0x22, YUV_420_888 = 0x23;
  private static final int WIDTH = 64, HEIGHT = 48, SRGB = 0x08810000;

  private static int told;

  public static void main(String[] args) throws Exception {
    HandlerThread thread = new HandlerThread("images");
    thread.start();
    Handler handler = new Handler(thread.getLooper());

    MediaCodecProbe.check("format de la surface", () -> {
      try (ImageReader reader = ImageReader.newInstance(WIDTH, HEIGHT, YUV_420_888, 2);
          ImageWriter writer = ImageWriter.newInstance(reader.getSurface(), 3)) {
        return describe(writer);
      }
    });
    MediaCodecProbe.check("format et taille demandés", () -> {
      try (ImageReader reader = ImageReader.newInstance(WIDTH, HEIGHT, RGBA_8888, 2);
          ImageWriter writer = ImageWriter.newInstance(reader.getSurface(), 1, RGB_565, 32, 16);
          ImageWriter built = new ImageWriter.Builder(reader.getSurface()).setMaxImages(2).setHardwareBufferFormat(RGBA_8888)
              .setDataSpace(SRGB).setUsage(0x33).build()) {
        return describe(writer) + " ; " + describe(built) + ", usage " + Long.toHexString(built.getUsage());
      }
    });
    MediaCodecProbe.check("RGBA_8888", () -> through(RGBA_8888, RGBA_8888));
    MediaCodecProbe.check("RGB_565", () -> through(RGB_565, RGB_565));
    MediaCodecProbe.check("YUV_420_888", () -> through(YUV_420_888, YUV_420_888));
    MediaCodecProbe.check("RGBA_8888 lue en YUV_420_888", () -> through(RGBA_8888, YUV_420_888));
    MediaCodecProbe.check("heure, cadre et couleurs", () -> {
      try (ImageReader reader = ImageReader.newInstance(WIDTH, HEIGHT, RGBA_8888, 2);
          ImageWriter writer = ImageWriter.newInstance(reader.getSurface(), 1)) {
        Image out = writer.dequeueInputImage();
        String before = out.getCropRect() + ", daté " + (out.getTimestamp() == Long.MIN_VALUE ? "à l'envoi" : out.getTimestamp());
        out.setTimestamp(123456789L);
        out.setCropRect(new Rect(8, 4, 40, 28));
        out.setDataSpace(SRGB);
        out.setFence(SyncFence.createEmpty());
        before += ", barrière " + out.getFence().isValid();
        writer.queueInputImage(out);
        writer.queueInputImage(writer.dequeueInputImage());
        try (Image in = reader.acquireNextImage(); Image next = reader.acquireNextImage()) {
          return before + " ; lue " + in.getCropRect() + ", " + in.getWidth() + "x" + in.getHeight() + ", heure " + in.getTimestamp()
              + ", espace " + hex(in.getDataSpace()) + " ; suivante " + next.getCropRect() + ", datée " + (next.getTimestamp() > 123456789L);
        }
      }
    });
    MediaCodecProbe.check("d'un lecteur à l'autre", () -> pass(RGBA_8888, RGBA_8888));
    MediaCodecProbe.check("d'un lecteur PRIVATE à l'autre", () -> pass(PRIVATE, PRIVATE));
    MediaCodecProbe.check("PRIVATE vers RGBA_8888", () -> pass(PRIVATE, RGBA_8888));
    MediaCodecProbe.check("places", () -> {
      try (ImageReader reader = ImageReader.newInstance(WIDTH, HEIGHT, RGBA_8888, 1);
          ImageWriter writer = ImageWriter.newInstance(reader.getSurface(), 1)) {
        Image first = writer.dequeueInputImage();
        long buffer = id(first);
        String out = "deuxième : " + MediaCodecProbe.thrown(() -> writer.dequeueInputImage());
        first.close();
        first = writer.dequeueInputImage();
        out += ", annulée puis reprise : " + (id(first) == buffer) + ", " + MediaCodecProbe.thrown(() -> {
          Image other = null;
          writer.queueInputImage(other);
          return "";
        });
        writer.queueInputImage(first);
        Image sent = first;
        out += ", envoyée : " + MediaCodecProbe.thrown(() -> sent.getWidth());
        writer.queueInputImage(writer.dequeueInputImage());
        // Two buffers in all (this image and the reader's): the third waits for the reader.
        Image held = reader.acquireNextImage();
        Thread later = new Thread(() -> {
          try {
            Thread.sleep(300);
          } catch (InterruptedException e) {
            throw new IllegalStateException(e);
          }
          held.close();
        });
        long start = System.nanoTime();
        later.start();
        Image third = writer.dequeueInputImage();
        long waited = (System.nanoTime() - start) / 1_000_000;
        out += ", troisième après " + (waited >= 250 && waited < 5000 ? "le lecteur" : waited + " ms") + " : " + (id(third) == buffer);
        later.join();
        return out;
      }
    });
    MediaCodecProbe.check("places rendues", () -> {
      try (ImageReader reader = ImageReader.newInstance(WIDTH, HEIGHT, RGBA_8888, 2);
          ImageWriter writer = ImageWriter.newInstance(reader.getSurface(), 2)) {
        told = 0;
        writer.setOnImageReleasedListener(w -> {
          synchronized (handler) {
            told += w == writer ? 1 : 100;
            handler.notifyAll();
          }
        }, handler);
        writer.dequeueInputImage().close();
        writer.queueInputImage(writer.dequeueInputImage());
        writer.queueInputImage(writer.dequeueInputImage());
        Image first = reader.acquireNextImage();
        Image second = reader.acquireNextImage();
        String out = "avant " + wait(handler, 1, 200);
        first.close();
        out += ", une " + wait(handler, 1, 5000);
        reader.detachImage(second);
        second.close();
        return out + ", détachée " + wait(handler, 2, 200);
      }
    });
    MediaCodecProbe.check("lecteur fermé", () -> {
      ImageReader reader = ImageReader.newInstance(WIDTH, HEIGHT, RGBA_8888, 1);
      Surface surface = reader.getSurface();
      ImageWriter writer = ImageWriter.newInstance(surface, 2);
      Image image = writer.dequeueInputImage();
      reader.close();
      String out = "envoyer : " + MediaCodecProbe.thrown(() -> {
        writer.queueInputImage(image);
        return "";
      }) + " ; prendre : " + MediaCodecProbe.thrown(() -> writer.dequeueInputImage()) + " ; nouvel écrivain : "
          + MediaCodecProbe.thrown(() -> ImageWriter.newInstance(surface, 1));
      writer.close();
      writer.close();
      surface.release();
      return out + " ; image : " + MediaCodecProbe.thrown(() -> image.getWidth()) + " ; surface libérée : "
          + MediaCodecProbe.thrown(() -> ImageWriter.newInstance(surface, 1));
    });
    MediaCodecProbe.check("arguments refusés", () -> {
      try (ImageReader reader = ImageReader.newInstance(WIDTH, HEIGHT, RGBA_8888, 1);
          ImageReader opaque = ImageReader.newInstance(WIDTH, HEIGHT, PRIVATE, 1)) {
        try (ImageWriter writer = ImageWriter.newInstance(opaque.getSurface(), 1);
            ImageWriter to = ImageWriter.newInstance(reader.getSurface(), 1)) {
          writer.queueInputImage(writer.dequeueInputImage());
          Image image = opaque.acquireNextImage();
          return MediaCodecProbe.thrown(() -> ImageWriter.newInstance(null, 1)) + " ; "
              + MediaCodecProbe.thrown(() -> ImageWriter.newInstance(reader.getSurface(), 0)) + " ; "
              + MediaCodecProbe.thrown(() -> ImageWriter.newInstance(reader.getSurface(), 1, 0x7F000001)) + " ; trop d'images : "
              + MediaCodecProbe.thrown(() -> ImageWriter.newInstance(reader.getSurface(), 64)) + " ; PRIVATE vers RGBA demandé : "
              + MediaCodecProbe.thrown(() -> {
                to.queueInputImage(image);
                return "";
              }) + " ; d'un autre écrivain : " + MediaCodecProbe.thrown(() -> {
                writer.queueInputImage(to.dequeueInputImage());
                return "";
              });
        }
      }
    });
    thread.quitSafely();
  }

  private static String describe(ImageWriter writer) {
    return writer.getWidth() + "x" + writer.getHeight() + ", " + writer.getMaxImages() + " image(s), format " + hex(writer.getFormat())
        + ", tampons " + hex(writer.getHardwareBufferFormat()) + ", espace " + hex(writer.getDataSpace());
  }

  /** An image of `from`, each of its bytes given, read in `to`. */
  private static String through(int from, int to) {
    try (ImageReader reader = ImageReader.newInstance(WIDTH, HEIGHT, to, 2);
        ImageWriter writer = ImageWriter.newInstance(reader.getSurface(), 2, from)) {
      Image out = writer.dequeueInputImage();
      StringBuilder text = new StringBuilder(out.getWidth() + "x" + out.getHeight() + ", format " + hex(out.getFormat()));
      Image.Plane[] planes = out.getPlanes();
      for (int p = 0; p < planes.length; ++p) {
        ByteBuffer b = planes[p].getBuffer();
        text.append(" [").append(planes[p].getPixelStride()).append('/').append(planes[p].getRowStride()).append(", ").append(b.capacity()).append(']');
        for (int i = 0; i < b.capacity(); ++i) b.put(i, (byte) (from == to ? i * 7 + i / 256 + p * 31 : i % 4 == 0 ? 255 : i % 4 == 3 ? 255 : 0));
      }
      long buffer = id(out);
      writer.queueInputImage(out);
      try (Image in = reader.acquireNextImage()) {
        text.append(" ; lue : format ").append(hex(in.getFormat())).append(", même tampon ").append(id(in) == buffer);
        Image.Plane[] read = in.getPlanes();
        for (int p = 0; p < read.length; ++p) {
          ByteBuffer b = read[p].getBuffer();
          if (from == to) {
            int wrong = 0;
            for (int i = 0; i < b.capacity(); ++i) if (b.get(i) != (byte) (i * 7 + i / 256 + p * 31)) ++wrong;
            text.append(", ").append(b.capacity()).append(" octets dont ").append(wrong).append(" faux");
          } else {
            text.append(String.format(", %02x", b.get(b.capacity() / 2)));
          }
        }
      }
      return text.toString();
    }
  }

  /** An image written for one reader, passed on from it to another. */
  private static String pass(int from, int to) {
    try (ImageReader first = ImageReader.newInstance(WIDTH, HEIGHT, from, 2);
        ImageReader second = ImageReader.newInstance(WIDTH, HEIGHT, to, 2);
        ImageWriter source = ImageWriter.newInstance(first.getSurface(), 2);
        ImageWriter writer = to == from ? ImageWriter.newInstance(second.getSurface(), 2) : ImageWriter.newInstance(second.getSurface(), 2, from)) {
      Image image = source.dequeueInputImage();
      if (from == RGBA_8888) image.getPlanes()[0].getBuffer().putInt(0, 0x04030201);
      long buffer = id(image);
      image.setTimestamp(77);
      source.queueInputImage(image);
      image = first.acquireNextImage();
      writer.queueInputImage(image);
      Image sent = image;
      String text = "rendue : " + MediaCodecProbe.thrown(() -> sent.getWidth());
      try (Image in = second.acquireNextImage()) {
        text += " ; reçue : " + in.getWidth() + "x" + in.getHeight() + ", format " + hex(in.getFormat()) + ", heure " + in.getTimestamp()
            + ", même tampon " + (id(in) == buffer);
        if (from == RGBA_8888) text += ", " + hex(in.getPlanes()[0].getBuffer().getInt(0));
      }
      // The place is free again, with another buffer.
      Image next = writer.dequeueInputImage();
      return text + ", suivante neuve " + (id(next) != buffer);
    }
  }

  /** What was told once it is `count` or more, after `millis` at most. */
  private static int wait(Object lock, int count, long millis) throws InterruptedException {
    long end = System.nanoTime() + millis * 1_000_000;
    synchronized (lock) {
      for (long left; told < count && (left = (end - System.nanoTime()) / 1_000_000) > 0;) lock.wait(left);
      return told;
    }
  }

  private static long id(Image image) {
    try (HardwareBuffer buffer = image.getHardwareBuffer()) {
      return buffer.getId();
    }
  }

  private static String hex(int value) {
    return "0x" + Integer.toHexString(value);
  }
}
