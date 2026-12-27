package aa.host;

import android.app.Activity;
import android.content.Context;
import android.graphics.Bitmap;
import android.graphics.Canvas;
import android.graphics.ImageDecoder;
import android.graphics.Movie;
import android.graphics.Paint;
import android.graphics.Rect;
import android.graphics.drawable.Animatable2;
import android.graphics.drawable.AnimatedImageDrawable;
import android.graphics.drawable.Drawable;
import android.os.Handler;
import android.os.Looper;
import android.view.View;
import android.widget.ImageView;
import java.io.ByteArrayInputStream;
import java.nio.ByteBuffer;
import java.nio.file.Files;
import java.nio.file.Paths;
import java.util.Arrays;
import java.util.zip.CRC32;

/**
 * Animated images as an application shows them (e2e process-animated-image, in platform-demo's
 * process): ImageDecoder.decodeDrawable gives an AnimatedImageDrawable, start() is all that is
 * asked of it, and the ImageView of the activity changes by itself. The test's script follows the
 * colours on the screen. image-colours-24x16.gif (red, green, blue, 1.5 s each, twice) was made by
 *   ffmpeg -bitexact -f lavfi -i color=red:s=24x16:r=2:d=1.5 -f lavfi -i color=lime:s=24x16:r=2:d=1.5
 *     -f lavfi -i color=blue:s=24x16:r=2:d=1.5 -filter_complex "[0]format=rgb24[a];[1]format=rgb24[b];
 *     [2]format=rgb24[c];[a][b][c]concat=n=3,fps=2/3,split[x][y];[x]palettegen=reserve_transparent=0[p];
 *     [y][p]paletteuse=dither=none" -loop 1 image-colours-24x16.gif
 * whose colours are then, by FFmpeg, FD0000, 00FE00 and 0000FE.
 */
public final class AnimatedImageProbe extends Animatable2.AnimationCallback {
  private static final int INVISIBLE = 4;

  /** An ImageView that counts the drawings its image asks for. */
  private static final class CountingView extends ImageView {
    int asked;

    CountingView(Context context) {
      super(context);
    }

    @Override
    public void invalidateDrawable(Drawable drawable) {
      asked++;
      super.invalidateDrawable(drawable);
    }

    @Override
    public void onFrameRateHint(Drawable drawable, float fps) {
      System.out.println(String.format(java.util.Locale.ROOT, "onFrameRateHint %.3f", fps));
      super.onFrameRateHint(drawable, fps);
    }
  }

  private final Handler main = new Handler(Looper.getMainLooper());
  private final byte[] file;
  private final CountingView view;
  private AnimatedImageDrawable image;
  private long started;
  private int phase;

  private AnimatedImageProbe(byte[] file, CountingView view) {
    this.file = file;
    this.view = view;
  }

  private static byte[] read(String name) throws Exception {
    return Files.readAllBytes(Paths.get("/data/local/tmp/" + name));
  }

  /** ProcessLauncher --probe: false leaves the application running. */
  public static Object run(Object application) throws Exception {
    movie(read("image-48x32.gif"));
    Activity activity = VideoProbe.activity();
    CountingView view = new CountingView((Context) activity);
    view.setBackgroundColor(0xFF808080);
    AnimatedImageProbe probe = new AnimatedImageProbe(read("image-colours-24x16.gif"), view);
    Drawable fixed = ImageDecoder.decodeDrawable(ImageDecoder.createSource(read("image-64x48.webp")));
    System.out.println("WebP d'une image : " + fixed.getClass().getSimpleName());
    probe.show(ImageDecoder.decodeDrawable(ImageDecoder.createSource(probe.file), (decoder, info, source) ->
        System.out.println(info.getMimeType() + ", animé " + info.isAnimated())));
    Activity.class.getMethod("setContentView", View.class).invoke(activity, view);
    return Boolean.FALSE;
  }

  private void show(Drawable drawable) {
    image = (AnimatedImageDrawable) drawable;
    System.out.println("image " + image.getIntrinsicWidth() + "x" + image.getIntrinsicHeight() + ", répétitions "
        + image.getRepeatCount() + ", en marche " + image.isRunning());
    image.registerAnimationCallback(this);
    view.setImageDrawable(image);
    if (phase == 1) image.setRepeatCount(-1);
    image.start();
  }

  @Override
  public void onAnimationStart(Drawable drawable) {
    started = System.nanoTime();
    System.out.println("onAnimationStart, en marche " + image.isRunning());
    // Past its first image. What follows waits for nothing to happen: only a delay can show it.
    if (phase == 1) main.postDelayed(this::hide, 2000);
  }

  @Override
  public void onAnimationEnd(Drawable drawable) {
    // The end is told when the last image appears (SkAnimatedImage::decodeNextFrame), not 1.5 s later.
    long lasted = (System.nanoTime() - started) / 1_000_000;
    System.out.println("onAnimationEnd, en marche " + image.isRunning()
        + (phase == 0 ? ", " + (lasted >= 7400 ? "après cinq images de 1,5 s" : lasted + " ms") : ""));
    if (phase++ != 0) return;
    view.setBackgroundColor(0xFF006400);
    main.postDelayed(() -> {
      try {
        show(ImageDecoder.decodeDrawable(ImageDecoder.createSource(file), (decoder, info, source) -> {
          decoder.setTargetSize(48, 32);
          decoder.setCrop(new Rect(8, 0, 40, 32));
          decoder.setPostProcessor(canvas -> {
            Paint white = new Paint();
            white.setColor(0xFFFFFFFF);
            canvas.drawRect(0, 24, 32, 32, white);
            return 0;
          });
        }));
      } catch (Exception e) {
        System.out.println("seconde image : " + e);
      }
    }, 1000);
  }

  private void hide() {
    System.out.println("visible : dessins demandés " + (view.asked > 0));
    view.setVisibility(INVISIBLE);
    main.postDelayed(() -> {  // the drawing already due is past
      int before = view.asked;
      main.postDelayed(() -> {
        System.out.println("cachée : dessins demandés en 3 s " + (view.asked - before));
        view.setVisibility(0);
        int hidden = view.asked;
        main.postDelayed(() -> stop(hidden), 2500);
      }, 3000);
    }, 2000);
  }

  private void stop(int hidden) {
    System.out.println("de nouveau visible : dessins demandés " + (view.asked > hidden));
    image.stop();
    main.postDelayed(() -> {
      int before = view.asked;
      main.postDelayed(() -> {
        System.out.println("arrêtée : dessins demandés en 3 s " + (view.asked - before));
        view.setBackgroundColor(0xFF204060);
      }, 3000);
    }, 2000);
  }

  /** The CRC-32 of the colours, A R G B, of what the movie draws on a clear bitmap. */
  private static String drawn(Movie movie) {
    Bitmap b = Bitmap.createBitmap(movie.width(), movie.height(), Bitmap.Config.ARGB_8888);
    movie.draw(new Canvas(b), 0, 0);
    int[] colors = new int[b.getWidth() * b.getHeight()];
    b.getPixels(colors, 0, b.getWidth(), 0, 0, b.getWidth(), b.getHeight());
    ByteBuffer bytes = ByteBuffer.allocate(4 * colors.length);
    for (int c : colors) bytes.putInt(c);
    CRC32 crc = new CRC32();
    crc.update(bytes.array());
    return String.format("%08X", crc.getValue());
  }

  /** Three pictures, of 200 ms each; by FFmpeg 9.0.2 the first is C6E72A50 (as in ImagesProbe). */
  private static void movie(byte[] gif) {
    Movie movie = Movie.decodeStream(new ByteArrayInputStream(gif));
    StringBuilder s = new StringBuilder("Movie " + movie.width() + "x" + movie.height() + ", " + movie.duration() + " ms, opaque "
        + movie.isOpaque() + " :");
    for (int time : new int[] {0, 250, 550, 0, 9999}) s.append(' ').append(movie.setTime(time)).append(' ').append(drawn(movie));
    System.out.println(s);
    Movie cut = Movie.decodeByteArray(gif, 0, gif.length - 1);
    System.out.println("Movie coupé : " + cut.width() + "x" + cut.height() + ", " + cut.duration() + " ms ; pas un GIF : "
        + Movie.decodeByteArray(Arrays.copyOfRange(gif, 1, 100), 0, 99));
  }
}
