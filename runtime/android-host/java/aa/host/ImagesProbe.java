package aa.host;

import android.graphics.Bitmap;
import android.graphics.BitmapFactory;
import android.graphics.BitmapRegionDecoder;
import android.graphics.ImageDecoder;
import android.graphics.Rect;

import java.io.ByteArrayInputStream;
import java.io.ByteArrayOutputStream;
import java.io.File;
import java.io.FileInputStream;
import java.io.FileOutputStream;
import java.nio.ByteBuffer;
import java.nio.file.Files;
import java.nio.file.Paths;
import java.util.Arrays;
import java.util.zip.CRC32;

/**
 * The three image decoders of the real framework (e2e host-images): BitmapFactory,
 * BitmapRegionDecoder and ImageDecoder, on a PNG and a JPEG that Bitmap.compress writes here.
 * Sizes and sampling, inBitmap, densities, a file descriptor read twice, regions inside and across
 * the edge of the image, target size, crop, EXIF orientation and post-processing; then a GIF and a
 * WebP, whole, reduced and cut; then Bitmap.compress to WebP. The PNG's
 * colours are exact; the JPEG's are compared within 6 levels. One line per check.
 */
public final class ImagesProbe {
  private ImagesProbe() {}

  private static final int W = 33, H = 17;

  private interface Check {
    String run() throws Throwable;
  }

  private static void check(String what, Check c) {
    String result;
    try {
      result = c.run();
    } catch (Throwable t) {
      result = failure(t);
    }
    System.out.println("images : " + what + " : " + result);
  }

  private static String failure(Throwable t) {
    return t.getClass().getSimpleName() + " (" + t.getMessage() + ")";
  }

  private static int color(int x, int y) {
    return 0xFF000000 | (x * 7) << 16 | (y * 15) << 8 | 0x40;
  }

  /** The place of the original the colour comes from, "x,y", or the colour itself. */
  private static String origin(int c) {
    int x = ((c >> 16) & 0xFF) / 7, y = ((c >> 8) & 0xFF) / 15;
    return color(x, y) == c ? x + "," + y : String.format("#%08X", c);
  }

  private static boolean near(int a, int b) {
    for (int shift = 0; shift < 32; shift += 8) {
      if (Math.abs(((a >> shift) & 0xFF) - ((b >> shift) & 0xFF)) > 6) return false;
    }
    return true;
  }

  private static String size(Bitmap b) {
    return b == null ? "null" : b.getWidth() + "x" + b.getHeight();
  }

  private static byte[] encode(Bitmap b, Bitmap.CompressFormat format) {
    ByteArrayOutputStream out = new ByteArrayOutputStream();
    if (!b.compress(format, 100, out)) throw new IllegalStateException("compress");
    return out.toByteArray();
  }

  private static BitmapFactory.Options options(int sample) {
    BitmapFactory.Options o = new BitmapFactory.Options();
    o.inSampleSize = sample;
    return o;
  }

  private static Bitmap decode(byte[] data, BitmapFactory.Options o) {
    return BitmapFactory.decodeByteArray(data, 0, data.length, o);
  }

  /** Four plain quarters: red, green / blue, yellow. */
  private static final int[] QUARTERS = {0xFFD32F2F, 0xFF388E3C, 0xFF1976D2, 0xFFFBC02D};

  private static Bitmap quarters(int w, int h) {
    int[] colors = new int[w * h];
    for (int y = 0; y < h; y++) {
      for (int x = 0; x < w; x++) colors[y * w + x] = QUARTERS[(y < h / 2 ? 0 : 2) + (x < w / 2 ? 0 : 1)];
    }
    return Bitmap.createBitmap(colors, w, h, Bitmap.Config.ARGB_8888);
  }

  /** The names of the quarters of a bitmap, in reading order. */
  private static String corners(Bitmap b) {
    String[] names = {"rouge", "vert", "bleu", "jaune"};
    int w = b.getWidth(), h = b.getHeight();
    StringBuilder s = new StringBuilder();
    for (int i = 0; i < 4; i++) {
      int c = b.getPixel((i & 1) == 0 ? w / 4 : w - 1 - w / 4, i < 2 ? h / 4 : h - 1 - h / 4);
      String name = String.format("#%08X", c);
      for (int k = 0; k < 4; k++) if (near(c, QUARTERS[k])) name = names[k];
      s.append(i == 0 ? "" : " ").append(name);
    }
    return s.toString();
  }

  /** The JPEG with an EXIF segment that gives its orientation. */
  private static byte[] oriented(byte[] jpeg, int orientation) {
    byte[] exif = {(byte) 0xFF, (byte) 0xE1, 0, 34, 'E', 'x', 'i', 'f', 0, 0, 'M', 'M', 0, 42, 0, 0, 0, 8, 0, 1,
        1, 0x12, 0, 3, 0, 0, 0, 1, 0, (byte) orientation, 0, 0, 0, 0, 0, 0};
    byte[] out = new byte[jpeg.length + exif.length];
    System.arraycopy(jpeg, 0, out, 0, 2);
    System.arraycopy(exif, 0, out, 2, exif.length);
    System.arraycopy(jpeg, 2, out, 2 + exif.length, jpeg.length - 2);
    return out;
  }

  /**
   * A lossless WebP of one colour (VP8L without transform, colour cache nor entropy image: five
   * prefix codes of a single symbol, then no bit at all per pixel), with the EXIF orientation 6 in
   * little-endian when asked.
   */
  private static byte[] webp(int w, int h, int color, boolean turned) {
    java.math.BigInteger bits = java.math.BigInteger.valueOf((w - 1) | (long) (h - 1) << 14);
    int at = 14 + 14 + 1 + 3 + 3; // the size, no alpha, version 0, the three absences
    int[] symbols = {(color >> 8) & 0xFF, (color >> 16) & 0xFF, color & 0xFF, color >>> 24, 0};
    for (int symbol : symbols) {
      // A simple code (1), of one symbol (0), written on 8 bits (1).
      bits = bits.or(java.math.BigInteger.valueOf(5 | symbol << 3).shiftLeft(at));
      at += 11;
    }
    byte[] vp8l = new byte[1 + (at + 7) / 8];
    vp8l[0] = 0x2F;
    for (int i = 0; i < at; i++) if (bits.testBit(i)) vp8l[1 + i / 8] |= (byte) (1 << i % 8);
    ByteArrayOutputStream out = new ByteArrayOutputStream();
    out.writeBytes(new byte[] {'W', 'E', 'B', 'P'});
    if (turned) chunk(out, "VP8X", new byte[] {8, 0, 0, 0, (byte) (w - 1), 0, 0, (byte) (h - 1), 0, 0});
    chunk(out, "VP8L", vp8l);
    if (turned) {
      chunk(out, "EXIF", new byte[] {'I', 'I', 42, 0, 8, 0, 0, 0, 1, 0, 0x12, 1, 3, 0, 1, 0, 0, 0, 6, 0, 0, 0, 0, 0, 0, 0});
    }
    ByteArrayOutputStream file = new ByteArrayOutputStream();
    chunk(file, "RIFF", out.toByteArray());
    return file.toByteArray();
  }

  private static void chunk(ByteArrayOutputStream out, String type, byte[] data) {
    for (int i = 0; i < 4; i++) out.write(type.charAt(i));
    for (int i = 0; i < 4; i++) out.write(data.length >> 8 * i);
    out.writeBytes(data);
    if (data.length % 2 != 0) out.write(0);
  }

  public static void main(String[] args) throws Throwable {
    int[] colors = new int[W * H];
    for (int y = 0; y < H; y++) for (int x = 0; x < W; x++) colors[y * W + x] = color(x, y);
    Bitmap original = Bitmap.createBitmap(colors, W, H, Bitmap.Config.ARGB_8888);
    byte[] png = encode(original, Bitmap.CompressFormat.PNG);
    byte[] jpeg = encode(quarters(65, 49), Bitmap.CompressFormat.JPEG);

    factory(original, png, jpeg);
    regions(png, jpeg);
    imageDecoder(png, encode(quarters(64, 48), Bitmap.CompressFormat.JPEG));
    check("WebP 5x3, entier, par 2 et par 3", () -> {
      byte[] webp = webp(5, 3, 0xFF336699, false);
      Bitmap b = decode(webp, null);
      return size(b) + String.format(" #%08X", b.getPixel(4, 2)) + ", " + size(decode(webp, options(2))) + ", "
          + size(decode(webp, options(3)));
    });
    check("WebP 5x3, orientation 6", () -> {
      byte[] webp = webp(5, 3, 0xFF336699, true);
      Bitmap b = ImageDecoder.decodeBitmap(ImageDecoder.createSource(webp));
      return "ImageDecoder " + size(b) + String.format(" #%08X", b.getPixel(2, 4)) + ", BitmapFactory "
          + size(decode(webp, null));
    });
    gifAndWebp(file("image-48x32.gif"), file("image-64x48.webp"));
    compressWebp(original);
  }

  /** The chunks of a WebP file, "?" when they do not fill it. */
  private static String chunks(byte[] f) {
    ByteBuffer b = ByteBuffer.wrap(f).order(java.nio.ByteOrder.LITTLE_ENDIAN);
    StringBuilder s = new StringBuilder();
    int at = 12;
    for (; at + 8 <= f.length; at += 8 + (b.getInt(at + 4) + 1) / 2 * 2) {
      s.append(s.length() == 0 ? "" : " ").append(new String(f, at, 4, java.nio.charset.StandardCharsets.US_ASCII).trim());
    }
    return at == f.length && b.getInt(4) + 8 == f.length ? s.toString() : "?";
  }

  /** Bitmap.compress to WebP: what is written, and read again by BitmapFactory. */
  private static void compressWebp(Bitmap original) {
    Bitmap clear = Bitmap.createBitmap(W, H, Bitmap.Config.ARGB_8888);
    clear.setPixels(new int[] {0x80FF0000, 0x4000FF00, 0xFF0000FF}, 0, 3, 5, 5, 3, 1);
    for (Bitmap.CompressFormat format : new Bitmap.CompressFormat[] {
        Bitmap.CompressFormat.WEBP, Bitmap.CompressFormat.WEBP_LOSSY, Bitmap.CompressFormat.WEBP_LOSSLESS}) {
      for (int quality : new int[] {0, 90, 100}) {
        check(format + " " + quality, () -> {
          StringBuilder s = new StringBuilder();
          for (Bitmap b : new Bitmap[] {original, clear}) {
            ByteArrayOutputStream out = new ByteArrayOutputStream();
            boolean done = b.compress(format, quality, out);
            BitmapFactory.Options o = options(1);
            Bitmap back = decode(out.toByteArray(), o);
            int[] before = new int[W * H], after = new int[W * H];
            b.getPixels(before, 0, W, 0, 0, W, H);
            back.getPixels(after, 0, W, 0, 0, W, H);
            boolean alpha = true;
            for (int i = 0; i < before.length; i++) alpha &= before[i] >>> 24 == after[i] >>> 24;
            s.append(s.length() == 0 ? "" : " ; ").append(done).append(' ').append(chunks(out.toByteArray())).append(", ")
                .append(size(back)).append(' ').append(o.outMimeType).append(", couleurs exactes ")
                .append(Arrays.equals(before, after)).append(", alpha exact ").append(alpha);
          }
          return s.toString();
        });
      }
    }
    check("WebP, qualités 0, 50 et 90 de plus en plus grandes", () -> {
      int[] sizes = new int[3];
      for (int i = 0; i < 3; i++) {
        ByteArrayOutputStream out = new ByteArrayOutputStream();
        original.compress(Bitmap.CompressFormat.WEBP_LOSSY, new int[] {0, 50, 90}[i], out);
        sizes[i] = out.size();
      }
      return "" + (sizes[0] < sizes[1] && sizes[1] < sizes[2]);
    });
    check("compress refusé : côté de 16384, ALPHA_8, flux qui lève", () -> {
      Bitmap wide = Bitmap.createBitmap(16384, 1, Bitmap.Config.ARGB_8888), mask = Bitmap.createBitmap(4, 4, Bitmap.Config.ALPHA_8);
      java.io.OutputStream full = new java.io.OutputStream() {
        @Override
        public void write(int b) throws java.io.IOException {
          throw new java.io.IOException("plein");
        }
      };
      StringBuilder s = new StringBuilder();
      ByteArrayOutputStream out = new ByteArrayOutputStream();
      s.append(wide.compress(Bitmap.CompressFormat.WEBP, 100, out)).append(' ').append(wide.compress(Bitmap.CompressFormat.PNG, 0, out));
      for (Bitmap.CompressFormat format : Bitmap.CompressFormat.values()) {
        s.append(", ").append(format).append(' ').append(mask.compress(format, 50, out)).append(' ').append(original.compress(format, 50, full));
      }
      return s.toString();
    });
  }

  private static byte[] file(String name) throws Throwable {
    return Files.readAllBytes(Paths.get("/data/local/tmp/" + name));
  }

  /** The CRC-32 of the colours, in the order of getPixels, A R G B. */
  private static String crc(Bitmap b) {
    int[] colors = new int[b.getWidth() * b.getHeight()];
    b.getPixels(colors, 0, b.getWidth(), 0, 0, b.getWidth(), b.getHeight());
    ByteBuffer bytes = ByteBuffer.allocate(4 * colors.length);
    for (int c : colors) bytes.putInt(c);
    CRC32 crc = new CRC32();
    crc.update(bytes.array());
    return size(b) + String.format(" %08X", crc.getValue());
  }

  /**
   * The GIF and the WebP of tests/unit/test_image_animation.cpp, through Skia's decoders. The two
   * CRC of the whole pictures are known: C6E72A50 by FFmpeg 9.0.2, D16B9E7D by Pillow 12.2.0.
   */
  private static void gifAndWebp(byte[] gif, byte[] webp) {
    byte[][] both = {gif, webp};
    String[] names = {"GIF", "WebP"};
    for (int i = 0; i < 2; i++) {
      byte[] data = both[i];
      byte[] cut = Arrays.copyOf(data, i == 0 ? 1100 : data.length * 3 / 4);
      check(names[i] + " entier", () -> {
        BitmapFactory.Options o = options(1);
        Bitmap b = decode(data, o);
        return crc(b) + " " + o.outMimeType + ", alpha " + b.hasAlpha() + ", ImageDecoder "
            + crc(ImageDecoder.decodeBitmap(ImageDecoder.createSource(data), (d, info, s) -> d.setMutableRequired(true)));
      });
      check(names[i] + ", tailles échantillonnées (1 2 3 5 7 100)", () -> {
        StringBuilder s = new StringBuilder();
        for (int sample : new int[] {1, 2, 3, 5, 7, 100}) s.append(' ').append(size(decode(data, options(sample))));
        return s.substring(1);
      });
      check(names[i] + ", ImageDecoder vers 20x10 et 100x90", () -> size(ImageDecoder.decodeBitmap(
          ImageDecoder.createSource(data), (d, info, s) -> d.setTargetSize(20, 10))) + ", " + size(ImageDecoder.decodeBitmap(
          ImageDecoder.createSource(data), (d, info, s) -> d.setTargetSize(100, 90))));
      check(names[i] + " coupé, BitmapFactory", () -> {
        Bitmap b = decode(cut, null);
        return size(b) + ", début identique " + (b.getPixel(5, 1) == decode(data, null).getPixel(5, 1)) + ", dernier pixel "
            + String.format("#%08X", b.getPixel(b.getWidth() - 1, b.getHeight() - 1));
      });
      check(names[i] + " coupé, ImageDecoder", () -> size(ImageDecoder.decodeBitmap(ImageDecoder.createSource(cut))));
      check(names[i] + " coupé, ImageDecoder qui accepte", () -> size(ImageDecoder.decodeBitmap(
          ImageDecoder.createSource(cut), (d, info, s) -> d.setOnPartialImageListener(e -> {
            System.out.println("images : image partielle, erreur " + e.getError());
            return true;
          }))));
      check(names[i] + " coupé dans son en-tête", () -> decode(Arrays.copyOf(data, 9), null) + ", "
          + size(ImageDecoder.decodeBitmap(ImageDecoder.createSource(Arrays.copyOf(data, 9)))));
    }
    check("région d'un WebP", () -> {
      BitmapRegionDecoder d = BitmapRegionDecoder.newInstance(webp, 0, webp.length);
      Bitmap whole = decode(webp, null);
      Bitmap even = d.decodeRegion(new Rect(10, 6, 30, 26), null), odd = d.decodeRegion(new Rect(11, 7, 31, 27), null);
      Bitmap edge = d.decodeRegion(new Rect(-4, -2, 6, 8), null);
      return size(even) + ", identique " + (even.getPixel(9, 9) == whole.getPixel(19, 15)) + ", impaire " + size(odd)
          + ", par 2 " + size(d.decodeRegion(new Rect(10, 6, 30, 26), options(2))) + ", au bord " + size(edge) + " "
          + String.format("#%08X", edge.getPixel(3, 5)) + " " + (edge.getPixel(8, 5) == whole.getPixel(4, 3));
    });
    check("région d'un GIF", () -> size(BitmapRegionDecoder.newInstance(gif, 0, gif.length)
        .decodeRegion(new Rect(0, 0, 4, 4), null)));
  }

  private static void factory(Bitmap original, byte[] png, byte[] jpeg) {
    check("bornes seules", () -> {
      StringBuilder s = new StringBuilder();
      for (byte[] data : new byte[][] {png, jpeg}) {
        BitmapFactory.Options o = options(0);
        o.inJustDecodeBounds = true;
        Bitmap b = decode(data, o);
        s.append(s.length() == 0 ? "" : " ; ").append(b).append(' ').append(o.outWidth).append('x').append(o.outHeight)
            .append(' ').append(o.outMimeType).append(' ').append(o.outConfig).append(' ').append(o.outColorSpace);
      }
      return s.toString();
    });
    check("PNG entier", () -> {
      Bitmap b = decode(png, null);
      return size(b) + ", identique " + b.sameAs(original) + ", modifiable " + b.isMutable() + ", alpha " + b.hasAlpha()
          + ", prémultiplié " + b.isPremultiplied();
    });
    check("tailles échantillonnées (1 2 3 4 5 6 8 16 100)", () -> {
      StringBuilder s = new StringBuilder();
      for (byte[] data : new byte[][] {png, jpeg}) {
        s.append(s.length() == 0 ? "PNG" : " ; JPEG");
        for (int sample : new int[] {1, 2, 3, 4, 5, 6, 8, 16, 100}) s.append(' ').append(size(decode(data, options(sample))));
      }
      return s.toString();
    });
    check("PNG, un pixel sur 4", () -> {
      Bitmap b = decode(png, options(4));
      return "le (0,0) vient de " + origin(b.getPixel(0, 0)) + ", le (3,2) de " + origin(b.getPixel(3, 2));
    });
    check("JPEG réduit par 2", () -> {
      Bitmap b = decode(jpeg, options(2));
      return size(b) + ", alpha " + b.hasAlpha() + ", " + corners(b);
    });
    check("densité 160 vers 240", () -> {
      BitmapFactory.Options o = new BitmapFactory.Options();
      o.inDensity = 160;
      o.inTargetDensity = 240;
      Bitmap b = decode(jpeg, o);
      return size(b) + ", outWidth " + o.outWidth + ", densité " + b.getDensity() + ", " + corners(b);
    });
    check("inBitmap", () -> {
      Bitmap reused = Bitmap.createBitmap(40, 40, Bitmap.Config.ARGB_8888);
      BitmapFactory.Options o = options(1);
      o.inBitmap = reused;
      Bitmap b = decode(png, o);
      return "même objet " + (b == reused) + ", " + size(b) + " dans " + b.getAllocationByteCount() + " octets, identique "
          + b.sameAs(original);
    });
    check("inBitmap trop petit", () -> {
      BitmapFactory.Options o = options(1);
      o.inBitmap = Bitmap.createBitmap(10, 10, Bitmap.Config.ARGB_8888);
      return size(decode(png, o));
    });
    check("inMutable et inPremultiplied=false", () -> {
      BitmapFactory.Options o = options(1);
      o.inMutable = true;
      o.inPremultiplied = false;
      Bitmap b = decode(png, o);
      return "modifiable " + b.isMutable() + ", prémultiplié " + b.isPremultiplied();
    });
    check("un descripteur lu deux fois", () -> {
      File file = File.createTempFile("image", ".png");
      try (FileOutputStream out = new FileOutputStream(file)) {
        out.write(new byte[] {1, 2, 3});
        out.write(png);
      }
      try (FileInputStream in = new FileInputStream(file)) {
        in.skip(3);
        BitmapFactory.Options o = options(1);
        o.inJustDecodeBounds = true;
        BitmapFactory.decodeFileDescriptor(in.getFD(), null, o);
        String bounds = o.outWidth + "x" + o.outHeight;
        o.inJustDecodeBounds = false;
        Bitmap b = BitmapFactory.decodeFileDescriptor(in.getFD(), null, o);
        return bounds + " puis " + size(b) + ", position " + in.getChannel().position();
      } finally {
        file.delete();
      }
    });
    check("données qui ne sont pas une image", () -> {
      BitmapFactory.Options o = options(1);
      return decode(new byte[100], o) + ", outWidth " + o.outWidth + ", outMimeType " + o.outMimeType;
    });
  }

  private static void regions(byte[] png, byte[] jpeg) throws Throwable {
    BitmapRegionDecoder d = BitmapRegionDecoder.newInstance(png, 0, png.length);
    check("région : taille de l'image", () -> d.getWidth() + "x" + d.getHeight());
    check("région 10,5-20,12", () -> {
      BitmapFactory.Options o = options(1);
      Bitmap b = d.decodeRegion(new Rect(10, 5, 20, 12), o);
      return size(b) + " (" + o.outWidth + "x" + o.outHeight + " " + o.outMimeType + "), coins " + origin(b.getPixel(0, 0))
          + " et " + origin(b.getPixel(9, 6)) + ", modifiable " + b.isMutable();
    });
    check("région au bord, -4,-2 à 6,8", () -> {
      Bitmap b = d.decodeRegion(new Rect(-4, -2, 6, 8), null);
      return size(b) + ", dehors " + origin(b.getPixel(3, 1)) + ", premier pixel " + origin(b.getPixel(4, 2)) + ", dernier "
          + origin(b.getPixel(9, 9));
    });
    check("région au bord, 28,12 à 40,24, un pixel sur 2", () -> {
      Bitmap b = d.decodeRegion(new Rect(28, 12, 40, 24), options(2));
      return size(b) + ", premier pixel " + origin(b.getPixel(0, 0)) + ", dehors " + origin(b.getPixel(4, 4));
    });
    check("région hors de l'image", () -> size(d.decodeRegion(new Rect(40, 0, 50, 10), null)));
    check("région dans un inBitmap", () -> {
      Bitmap reused = Bitmap.createBitmap(6, 12, Bitmap.Config.ARGB_8888);
      reused.eraseColor(0xFF00FF00);
      BitmapFactory.Options o = options(1);
      o.inBitmap = reused;
      Bitmap b = d.decodeRegion(new Rect(2, 3, 12, 11), o);
      return "même objet " + (b == reused) + ", " + size(b) + ", (0,0) " + origin(b.getPixel(0, 0)) + ", (5,7) "
          + origin(b.getPixel(5, 7)) + ", (5,8) " + String.format("#%08X", b.getPixel(5, 8));
    });
    check("région après recycle", () -> {
      d.recycle();
      return "largeur " + d.getWidth();
    });
    check("région d'un JPEG lu dans un flux, par 2", () -> {
      BitmapRegionDecoder j = BitmapRegionDecoder.newInstance(new ByteArrayInputStream(jpeg));
      Bitmap b = j.decodeRegion(new Rect(12, 4, 52, 44), options(2));
      return size(b) + ", " + corners(b);
    });
    check("région d'un fichier", () -> {
      File file = File.createTempFile("image", ".jpg");
      try (FileOutputStream out = new FileOutputStream(file)) {
        out.write(jpeg);
      }
      try {
        BitmapRegionDecoder j = BitmapRegionDecoder.newInstance(file.getPath());
        return j.getWidth() + "x" + j.getHeight() + ", " + corners(j.decodeRegion(new Rect(0, 0, 65, 49), options(8)));
      } finally {
        file.delete();
      }
    });
    check("région d'autre chose qu'une image", () -> {
      BitmapRegionDecoder.newInstance(Arrays.copyOf(new byte[] {'G', 'I', 'F', '8', '9', 'a'}, 64), 0, 64);
      return "acceptée";
    });
  }

  private static String decoded(byte[] data, ImageDecoder.OnHeaderDecodedListener listener) throws Throwable {
    ImageDecoder.Source source = ImageDecoder.createSource(data);
    Bitmap b = listener == null ? ImageDecoder.decodeBitmap(source) : ImageDecoder.decodeBitmap(source, listener);
    return size(b) + ", " + corners(b) + ", modifiable " + b.isMutable() + ", alpha " + b.hasAlpha();
  }

  private static void imageDecoder(byte[] png, byte[] jpeg) {
    check("ImageDecoder", () -> decoded(jpeg, (d, info, s) -> System.out.println(
        "images : en-tête " + info.getSize() + " " + info.getMimeType())));
    check("ImageDecoder vers 100x30", () -> decoded(jpeg, (d, info, s) -> d.setTargetSize(100, 30)));
    check("ImageDecoder vers 20x20", () -> decoded(jpeg, (d, info, s) -> d.setTargetSize(20, 20)));
    check("ImageDecoder par 4", () -> decoded(jpeg, (d, info, s) -> d.setTargetSampleSize(4)));
    check("ImageDecoder coupé à droite", () -> decoded(jpeg, (d, info, s) -> d.setCrop(new Rect(32, 0, 64, 48))));
    check("ImageDecoder modifiable", () -> decoded(jpeg, (d, info, s) -> d.setMutableRequired(true)));
    for (int i = 1; i <= 8; i++) {
      int orientation = i;
      check("ImageDecoder, orientation EXIF " + i, () -> decoded(oriented(jpeg, orientation), null));
    }
    check("ImageDecoder, orientation 6 vers 30x40", () -> decoded(oriented(jpeg, 6), (d, info, s) -> {
      System.out.println("images : en-tête " + info.getSize());
      d.setTargetSize(30, 40);
    }));
    check("BitmapFactory, orientation 6 ignorée", () -> {
      Bitmap b = decode(oriented(jpeg, 6), null);
      return size(b) + ", " + corners(b);
    });
    check("ImageDecoder avec PostProcessor", () -> decoded(jpeg, (d, info, s) -> d.setPostProcessor(canvas -> {
      canvas.drawColor(0xFF1976D2);
      return -3; // PixelFormat.TRANSLUCENT
    })));
    check("ImageDecoder, limite de mémoire", () -> decoded(jpeg, (d, info, s) -> d.setAllocationLimit(1000)));
    check("ImageDecoder, données illisibles", () -> {
      try {
        ImageDecoder.decodeBitmap(ImageDecoder.createSource(new byte[50]));
        return "acceptées";
      } catch (java.io.IOException e) {
        return "IOException";
      }
    });
    check("ImageDecoder, PNG vers 66x34", () -> size(ImageDecoder.decodeBitmap(ImageDecoder.createSource(png),
        (d, info, s) -> d.setTargetSize(66, 34))));
  }
}
