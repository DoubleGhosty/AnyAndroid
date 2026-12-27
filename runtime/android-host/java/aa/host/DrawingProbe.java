package aa.host;

import android.graphics.Bitmap;
import android.graphics.Matrix;
import android.graphics.Paint;
import android.graphics.Path;
import android.graphics.PathIterator;
import android.graphics.RectF;
import android.graphics.Region;
import android.graphics.RenderEffect;
import android.graphics.Shader;
import android.graphics.Typeface;
import android.os.Looper;
import java.lang.reflect.Proxy;
import java.nio.ByteBuffer;

/**
 * Drawing functions of android.graphics that applications such as the Play Store and Gmail call:
 * paths, regions, render effects, outlines of text, bitmaps of every Config, variable fonts and
 * the end of a RenderNodeAnimator (e2e host-drawing).
 */
public final class DrawingProbe {
  private DrawingProbe() {}

  private static String bounds(Path path) {
    RectF r = new RectF();
    path.computeBounds(r, true);
    return r.left + "," + r.top + "," + r.right + "," + r.bottom;
  }

  private static String segments(Path path) {
    String[] verbs = {"M", "L", "Q", "K", "C", "Z", "fin"};
    StringBuilder out = new StringBuilder();
    for (PathIterator it = path.getPathIterator(); it.hasNext(); ) {
      PathIterator.Segment s = it.next();
      out.append(out.length() == 0 ? "" : " ").append(verbs[s.getVerb()]);
      float[] points = s.getPoints();
      int[] counts = {2, 4, 6, 6, 8, 0, 0};
      for (int i = 0; i < counts[s.getVerb()]; i++) out.append(i == 0 ? "" : ",").append(points[i]);
    }
    return out.toString();
  }

  private static void paths() {
    Path square = new Path();
    square.addRect(0, 0, 10, 10, Path.Direction.CW);
    Matrix matrix = new Matrix();
    matrix.setScale(2, 3);
    matrix.postTranslate(5, 7);
    Path sum = new Path();
    sum.moveTo(1, 1);
    sum.quadTo(2, 3, 4, 1);
    sum.addPath(square, matrix);
    System.out.println("chemin ajouté : " + bounds(sum));
    System.out.println("  " + segments(sum));

    Path triangle = new Path();
    triangle.moveTo(0, 0);
    triangle.lineTo(20, 0);
    triangle.lineTo(0, 20);
    triangle.close();
    Region region = new Region();
    boolean filled = region.setPath(triangle, new Region(0, 0, 100, 100));
    Path boundary = new Path();
    System.out.println("région : " + filled + ", contient (3,3) " + region.contains(3, 3) + ", (18,18) "
        + region.contains(18, 18) + ", contour " + region.getBoundaryPath(boundary) + " " + bounds(boundary)
        + ", vide " + new Region().getBoundaryPath(new Path()));
  }

  private static void outlines() {
    Paint paint = new Paint();
    Reflect.call(paint, "setTextSize", 40f);
    Path letter = new Path();
    Reflect.call(paint, "getTextPath", "I", 0, 1, 0f, 0f, letter);
    RectF r = new RectF();
    letter.computeBounds(r, true);
    // The capital height of Roboto is 0.711 em, on the baseline.
    System.out.println("contour du texte : hauteur " + Math.round(r.bottom - r.top) + ", ligne de base "
        + Math.round(r.bottom) + ", vide " + letter.isEmpty());
    Reflect.call(paint, "setStyle", Enum.valueOf((Class) Reflect.type("android.graphics.Paint$Style"), "STROKE"));
    Reflect.call(paint, "setStrokeWidth", 4f);
    Path line = new Path(), stroke = new Path();
    line.moveTo(10, 10);
    line.lineTo(30, 10);
    System.out.println("trait rempli : " + Reflect.call(paint, "getFillPath", line, stroke) + " " + bounds(stroke));
  }

  private static void bitmaps() {
    int[] colors = {0xffff0000, 0x8000ff00, 0xff0000ff, 0x00000000, 0xffffffff, 0xff102030};
    for (String name : new String[] {"ARGB_8888", "RGB_565", "ALPHA_8", "RGBA_F16"}) {
      Bitmap b = Bitmap.createBitmap(3, 2, (Bitmap.Config) Enum.valueOf(Bitmap.Config.class, name));
      b.setPixels(colors, 0, 3, 0, 0, 3, 2);
      int bytes = b.getAllocationByteCount();
      ByteBuffer buffer = ByteBuffer.allocate(bytes);
      Reflect.call(b, "copyPixelsToBuffer", buffer);
      Bitmap copy = Bitmap.createBitmap(3, 2, (Bitmap.Config) Enum.valueOf(Bitmap.Config.class, name));
      buffer.rewind();
      Reflect.call(copy, "copyPixelsFromBuffer", buffer);
      boolean same = true;
      for (int i = 0; i < 6; i++) same &= b.getPixel(i % 3, i / 3) == copy.getPixel(i % 3, i / 3);
      StringBuilder first = new StringBuilder();
      for (int i = 0; i < Math.min(8, bytes); i++) first.append(String.format("%02x", buffer.get(i)));
      System.out.println("bitmap " + name + " : ligne " + Reflect.call(b, "getRowBytes") + ", total " + bytes
          + ", octets " + first + ", copie identique " + same + ", couleur "
          + String.format("%08x", (Integer) Reflect.call(Reflect.call(b, "getColor", 1, 0), "toArgb")));
    }
    Bitmap b = Bitmap.createBitmap(colors, 3, 2, Bitmap.Config.ARGB_8888);
    Bitmap alpha = (Bitmap) Reflect.call(b, "extractAlpha");
    System.out.println("alpha extrait : " + Reflect.call(alpha, "getConfig") + " "
        + String.format("%08x %08x %08x", alpha.getPixel(0, 0), alpha.getPixel(1, 0), alpha.getPixel(0, 1)));
  }

  private static void effects() {
    RenderEffect offset = RenderEffect.createOffsetEffect(3, 4);
    RenderEffect blur = RenderEffect.createBlurEffect(5, 5, offset, Shader.TileMode.CLAMP);
    RenderEffect chain = RenderEffect.createChainEffect(blur, offset);
    System.out.println("effets : " + offset.getClass().getSimpleName() + ", chaîne " + (chain != null));
  }

  private static float width(Object paint) {
    return (Float) Reflect.call(paint, "measureText", "Hamburgefonstiv");
  }

  /** Through a Parcel, as an icon of a notification or of a shortcut: in place when small, else in shared memory. */
  private static void parcels() {
    Class<?> parcelClass = Reflect.type("android.os.Parcel");
    for (int side : new int[] {8, 200}) {
      Bitmap b = Bitmap.createBitmap(side, side, Bitmap.Config.ARGB_8888);
      b.eraseColor(0x80ff0000);
      b.setPixels(new int[] {0xff00ff00}, 0, 1, side - 1, side - 1, 1, 1);
      Object parcel = Reflect.callStatic(parcelClass, "obtain");
      Reflect.call(b, "writeToParcel", parcel, 0);
      Reflect.call(parcel, "setDataPosition", 0);
      b.eraseColor(0xffffffff);  // the parcel keeps what was written
      Bitmap read = (Bitmap) Reflect.call(Reflect.getStatic(Bitmap.class, "CREATOR"), "createFromParcel", parcel);
      System.out.println("parcelle " + side + " : descripteurs " + Reflect.call(parcel, "hasFileDescriptors")
          + ", tout lu " + (((Integer) Reflect.call(parcel, "dataAvail")) == 0) + ", " + read.getWidth() + "x"
          + read.getHeight() + String.format(" %08x %08x", read.getPixel(0, 0), read.getPixel(side - 1, side - 1))
          + ", modifiable " + read.isMutable() + ", densité gardée " + (read.getDensity() == b.getDensity())
          + ", partagé " + Reflect.call(read, "isShared"));
      Reflect.call(parcel, "recycle");
      Bitmap shared = (Bitmap) Reflect.call(read, "asShared");
      System.out.println("  partage : " + Reflect.call(shared, "isShared") + ", le même " + (shared == read)
          + String.format(" %08x", shared.getPixel(side - 1, side - 1)));
    }
  }

  private static void fonts() {
    Paint paint = new Paint();
    Reflect.call(paint, "setTextSize", 100f);
    Object regular = Reflect.getStatic(Typeface.class, "DEFAULT");
    boolean weight = (Boolean) Reflect.call(regular, "isSupportedAxes", 0x77676874);  // 'wght'
    boolean other = (Boolean) Reflect.call(regular, "isSupportedAxes", 0x7a7a7a7a);   // 'zzzz'
    float normal = width(paint);
    boolean heavy = (Boolean) Reflect.call(paint, "setFontVariationSettings", "'wght' 900");
    float heavier = width(paint);
    boolean unknown = (Boolean) Reflect.call(paint, "setFontVariationSettings", "'zzzz' 1");
    System.out.println("police variable : axe wght " + weight + ", axe inconnu " + other + ", graisse 900 " + heavy
        + ", largeurs " + normal + " " + heavier + ", réglage inconnu " + unknown + ", garde le précédent "
        + "'wght' 900".equals(Reflect.call(paint, "getFontVariationSettings")));
    // The settings fix the coordinates: a bold style adds a synthetic bold only.
    Paint back = new Paint();
    Reflect.call(back, "setTextSize", 100f);
    Reflect.call(back, "setFontVariationOverride", "'wght' 900");
    float overridden = width(back);
    Reflect.call(back, "setFontVariationOverride", (Object) null);
    System.out.println("surcharge : comme le réglage " + (overridden == heavier) + ", retirée " + (width(back) == normal));
    // Through the Typeface's own builder, as downloadable fonts.
    Object list = Reflect.callStatic(Reflect.type("android.graphics.fonts.FontVariationAxis"),
        "fromFontVariationSettings", "'wght' 100");
    Object thin = Reflect.callStatic(Typeface.class, "createFromTypefaceWithVariation", regular,
        java.util.Arrays.asList((Object[]) list));
    Paint light = new Paint();
    Reflect.call(light, "setTextSize", 100f);
    Reflect.call(light, "setTypeface", thin);
    System.out.println("graisse 100 : largeur " + width(light) + ", style "
        + Reflect.call(thin, "getStyle") + ", poids " + Reflect.call(thin, "getWeight"));
  }

  /** A RenderNodeAnimator (circular reveals, ripples) tells its end after its delay and duration. */
  private static void animator() throws Exception {
    Reflect.callStatic(Looper.class, "prepare");
    Class<?> host = Reflect.type("android.graphics.RenderNode$AnimationHost");
    Object hostProxy = Proxy.newProxyInstance(host.getClassLoader(), new Class<?>[] {host},
        (proxy, method, args) -> method.getReturnType() == boolean.class ? Boolean.TRUE : null);
    Object node = Reflect.callStatic(Reflect.type("android.graphics.RenderNode"), "create", "animé", hostProxy);
    Object animator = Reflect.newInstance(Reflect.type("android.view.RenderNodeAnimator"), 11, 0f);  // ALPHA
    Reflect.call(animator, "setDuration", 120L);
    Reflect.call(animator, "setTarget", node);
    StringBuilder events = new StringBuilder();
    Class<?> listener = Reflect.type("android.animation.Animator$AnimatorListener");
    Object listenerProxy = Proxy.newProxyInstance(listener.getClassLoader(), new Class<?>[] {listener},
        (proxy, method, args) -> {
          if (method.getName().equals("hashCode")) return 1;
          if (method.getName().equals("equals")) return proxy == args[0];
          events.append(events.length() == 0 ? "" : ", ").append(method.getName());
          if (method.getName().equals("onAnimationEnd")) Reflect.call(Reflect.callStatic(Looper.class, "myLooper"), "quit");
          return null;
        });
    Reflect.call(animator, "addListener", listenerProxy);
    long start = System.nanoTime();
    Reflect.call(animator, "start");
    boolean running = (Boolean) Reflect.call(animator, "isRunning");
    Reflect.callStatic(Looper.class, "loop");
    long ms = (System.nanoTime() - start) / 1000000;
    System.out.println("animation : " + events + ", en cours " + running + ", après sa durée " + (ms >= 115));
  }

  public static void main(String[] args) throws Exception {
    Typeface.loadPreinstalledSystemFontMap();
    paths();
    outlines();
    bitmaps();
    parcels();
    effects();
    fonts();
    animator();
  }
}
