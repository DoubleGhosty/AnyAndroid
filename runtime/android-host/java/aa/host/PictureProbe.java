package aa.host;

import android.graphics.Bitmap;
import android.graphics.Canvas;
import android.graphics.Paint;
import android.graphics.Picture;
import android.graphics.Rect;

/**
 * android.graphics.Picture as SVG libraries use it: drawings recorded once, then played on canvases (e2e host-picture).
 * Each line gives colours of pixels.
 */
public final class PictureProbe {
  private PictureProbe() {}

  private static Paint paint(int color) {
    Paint p = new Paint();
    p.setColor(color);
    return p;
  }

  private static String pixels(Bitmap bitmap, int... at) {
    StringBuilder out = new StringBuilder();
    for (int i = 0; i < at.length; i += 2) {
      out.append(i == 0 ? "" : " ").append(String.format("%08x", bitmap.getPixel(at[i], at[i + 1])));
    }
    return out.toString();
  }

  private static Bitmap blank() {
    Bitmap bitmap = Bitmap.createBitmap(40, 20, Bitmap.Config.ARGB_8888);
    bitmap.eraseColor(0xffffffff);
    return bitmap;
  }

  private static String drawn(Picture picture) {
    Bitmap bitmap = blank();
    picture.draw(new Canvas(bitmap));
    return pixels(bitmap, 2, 2, 12, 2, 30, 10);
  }

  public static void main(String[] args) {
    Picture picture = new Picture();
    System.out.println("neuve : " + picture.getWidth() + "x" + picture.getHeight() + ", " + drawn(picture));
    Canvas canvas = picture.beginRecording(20, 10);
    canvas.drawRect(0, 0, 10, 10, paint(0xffff0000));
    Picture partial = new Picture(picture);
    canvas.drawRect(10, 0, 20, 10, paint(0xff0000ff));
    System.out.println("toile : " + canvas.getWidth() + "x" + canvas.getHeight() + ", matérielle " + canvas.isHardwareAccelerated());
    picture.endRecording();
    Picture copy = new Picture(picture);
    System.out.println("jouée : " + picture.getWidth() + "x" + picture.getHeight() + ", " + drawn(picture));
    System.out.println("copie en cours d'enregistrement : " + partial.getWidth() + "x" + partial.getHeight() + ", " + drawn(partial));

    // Canvas.drawPicture into a rectangle, twice its size, on a translated canvas.
    Bitmap bitmap = blank();
    Canvas large = new Canvas(bitmap);
    large.translate(4, 0);
    large.drawPicture(picture, new Rect(0, 0, 40, 20));
    System.out.println("agrandie : " + pixels(bitmap, 2, 2, 5, 19, 23, 19, 25, 1, 39, 1));

    // Bitmaps of Config.HARDWARE, as Settings and the launchers make their icons' shapes: usable on any canvas here.
    Object hardware = Enum.valueOf(Bitmap.Config.class, "HARDWARE");
    Bitmap rendered = (Bitmap) Reflect.callStatic(Bitmap.class, "createBitmap", picture, 40, 20, hardware);
    Bitmap copied = (Bitmap) Reflect.call(bitmap, "copy", hardware, false);
    Bitmap target = blank();
    Reflect.call(new Canvas(target), "drawBitmap", rendered, 0f, 0f, null);
    Reflect.call(new Canvas(target), "drawBitmap", copied, 30f, 0f, null);
    System.out.println("matérielle : " + rendered.getWidth() + "x" + rendered.getHeight() + ", modifiable "
        + Reflect.call(rendered, "isMutable") + ", " + pixels(rendered, 2, 2, 19, 19, 21, 1, 39, 19) + ", dessinée "
        + pixels(target, 2, 2, 21, 1, 31, 1, 39, 1));

    // Recorded again: the copy keeps the first drawing. drawn() ends a recording that was left open.
    picture.beginRecording(8, 8).drawColor(0xff00ff00);
    System.out.println("refaite : " + picture.getWidth() + "x" + picture.getHeight() + ", " + drawn(picture) + ", copie " + drawn(copy));

    // A picture in a picture.
    Picture outer = new Picture();
    Canvas c = outer.beginRecording(40, 20);
    c.translate(20, 5);
    c.drawPicture(copy);
    outer.endRecording();
    System.out.println("emboîtée : " + drawn(outer));
  }
}
