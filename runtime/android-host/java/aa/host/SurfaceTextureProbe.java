package aa.host;

import android.graphics.Canvas;
import android.graphics.Paint;
import android.graphics.Rect;
import android.graphics.SurfaceTexture;
import android.media.Image;
import android.media.ImageWriter;
import android.media.MediaCodec;
import android.media.MediaFormat;
import android.opengl.EGL14;
import android.opengl.EGLExt;
import android.opengl.EGLSurface;
import android.opengl.GLES20;
import android.os.Handler;
import android.os.HandlerThread;
import android.view.Surface;
import java.util.List;
import java.util.concurrent.CountDownLatch;
import java.util.concurrent.TimeUnit;

/**
 * android.graphics.SurfaceTexture with each kind of producer (e2e process-surface-texture), in
 * platform-demo's process: a Canvas, OpenGL ES through an EGL window surface, an ImageWriter, and a video decoder.
 * Its images are drawn as GL_TEXTURE_EXTERNAL_OES through its transform into a pbuffer, whose four
 * quadrants are read back (top left, top right, bottom left, bottom right). Also: when
 * onFrameAvailable is called, the images replaced while they wait, the timestamps, the OpenGL state
 * around updateTexImage, attaching and detaching, and the exceptions. Skipped without an OpenGL
 * driver or an H.264 decoder.
 */
public final class SurfaceTextureProbe {
  private SurfaceTextureProbe() {}

  private static final int GL_TEXTURE_BINDING_EXTERNAL_OES = 0x8D67, GL_TEXTURE_BINDING_2D = 0x8069, GL_TEXTURE_2D = 0x0DE1,
      GL_TEXTURE_MIN_FILTER = 0x2801, GL_TEXTURE_WRAP_S = 0x2802, GL_UNPACK_ALIGNMENT = 0x0CF5, GL_TEXTURE1 = 0x84C1,
      GL_TEXTURE0 = 0x84C0, GL_EXTENSIONS = 0x1F03;
  private static final int[] COLORS = {0xFFFF0000, 0xFF00FF00, 0xFF0000FF, 0xFFFFFFFF};

  /** What onFrameAvailable told, on a thread of its own. */
  private static final class Listener implements SurfaceTexture.OnFrameAvailableListener {
    static final HandlerThread thread = new HandlerThread("images");
    static Handler handler;
    private int calls;

    static Listener on(SurfaceTexture texture) {
      if (handler == null) {
        thread.start();
        handler = new Handler(thread.getLooper());
      }
      Listener l = new Listener();
      texture.setOnFrameAvailableListener(l, handler);
      return l;
    }

    @Override
    public synchronized void onFrameAvailable(SurfaceTexture texture) {
      ++calls;
      notifyAll();
    }

    /** The calls so far, once there are at least that many (or after ten seconds). */
    synchronized int await(int count) throws InterruptedException {
      long end = System.nanoTime() + 10_000_000_000L;
      while (calls < count && System.nanoTime() < end) wait(100);
      return calls;
    }

    /** The calls once those already posted are done. */
    int settled() throws InterruptedException {
      CountDownLatch done = new CountDownLatch(1);
      handler.post(done::countDown);
      done.await(10, TimeUnit.SECONDS);
      return await(0);
    }
  }

  private interface Call {
    void run() throws Exception;
  }

  private static String thrown(Call call) throws Exception {
    try {
      call.run();
      return "rien";
    } catch (RuntimeException e) {
      return e.getClass().getSimpleName() + "(" + e.getMessage() + ")";
    }
  }

  private static int integer(int name) {
    int[] v = new int[1];
    GLES20.glGetIntegerv(name, v, 0);
    return v[0];
  }

  private static String parameter(int name) {
    int[] v = new int[1];
    GLES20.glGetTexParameteriv(OffscreenGl.GL_TEXTURE_EXTERNAL_OES, name, v, 0);
    return "0x" + Integer.toHexString(v[0]);
  }

  private static float[] transform(SurfaceTexture texture) {
    float[] m = new float[16];
    texture.getTransformMatrix(m);
    return m;
  }

  /** The 2D part of a transform: x' = a x + b y + e, y' = c x + d y + f, as "a b e / c d f". */
  private static String text(float[] m) {
    return String.format("%.0f %.0f %.0f / %.0f %.0f %.0f", m[0], m[4], m[12], m[1], m[5], m[13]);
  }

  private static void drawQuadrants(Surface surface, int[] colors) {
    Canvas canvas = surface.lockCanvas(null);
    Paint paint = new Paint();
    for (int i = 0; i < 4; ++i) {
      paint.setColor(colors[i]);
      canvas.drawRect(i % 2 * 8, i / 2 * 8, i % 2 * 8 + 8, i / 2 * 8 + 8, paint);
    }
    surface.unlockCanvasAndPost(canvas);
  }

  private static void fill(Surface surface, int color) {
    Canvas canvas = surface.lockCanvas(null);
    canvas.drawColor(color);
    surface.unlockCanvasAndPost(canvas);
  }

  /** ProcessLauncher --probe: true ends the application. */
  public static Object run(Object application) throws Exception {
    OffscreenGl gl = OffscreenGl.create(16);
    if (gl == null) {
      System.out.println("[SKIP] pas de pilote OpenGL : EGL_NO_DISPLAY");
      return Boolean.TRUE;
    }
    String extensions = " " + GLES20.glGetString(GL_EXTENSIONS) + " ";
    System.out.println("extensions : " + extensions.contains(" GL_OES_EGL_image_external ") + " "
        + extensions.contains(" GL_OES_EGL_image_external_essl3 "));
    int es2 = OffscreenGl.program(false), es3 = OffscreenGl.program(true);
    canvas(gl, es2);
    openGl(gl, es3);
    written(gl, es2);
    errors(gl);
    if (VideoClip.decoderAvailable()) {
      video(gl, es2, 0);
      video(gl, es3, 90);
    } else {
      System.out.println("[SKIP] vidéo : pas de décodeur H.264 (Media Foundation)");
    }
    System.out.println("glGetError 0x" + Integer.toHexString(GLES20.glGetError()));
    return Boolean.TRUE;
  }

  private static void canvas(OffscreenGl gl, int program) throws Exception {
    int name = OffscreenGl.texture();
    SurfaceTexture texture = new SurfaceTexture(name);
    Listener listener = Listener.on(texture);
    texture.setDefaultBufferSize(16, 16);
    Surface surface = new Surface(texture);
    float[] before = transform(texture);
    texture.updateTexImage();
    System.out.println("avant une image : transformation " + text(before) + ", heure " + texture.getTimestamp() + ", texture liée "
        + (integer(GL_TEXTURE_BINDING_EXTERNAL_OES) == name) + ", filtre " + parameter(GL_TEXTURE_MIN_FILTER) + ", bords "
        + parameter(GL_TEXTURE_WRAP_S));
    long start = System.nanoTime();
    drawQuadrants(surface, COLORS);
    int calls = listener.await(1);
    // Another unit and another unpacking of the application's: left as they were.
    GLES20.glPixelStorei(GL_UNPACK_ALIGNMENT, 8);
    texture.updateTexImage();
    long time = texture.getTimestamp();
    System.out.println("canevas : appels " + calls + ", transformation " + text(transform(texture)) + ", à l'heure "
        + (time >= start && time <= System.nanoTime()) + ", alignement " + integer(GL_UNPACK_ALIGNMENT) + ", image "
        + gl.draw(program, transform(texture)));
    GLES20.glPixelStorei(GL_UNPACK_ALIGNMENT, 4);
    // Three images without anyone to take them: the last one replaces the others, and is told once.
    for (int color : new int[] {0xFF101010, 0xFF202020, 0xFF303030}) fill(surface, color);
    calls = listener.settled();
    texture.updateTexImage();
    String shown = gl.draw(program, transform(texture)).substring(0, 8);
    long last = texture.getTimestamp();
    texture.updateTexImage();
    System.out.println("trois images de suite : appels " + calls + ", montrée " + shown + ", puis rien de neuf " + (texture.getTimestamp() == last));
    fill(surface, 0xFF404040);
    System.out.println("après : appels " + listener.await(3));
    texture.updateTexImage();
    texture.releaseTexImage();
    System.out.println("releaseTexImage : heure " + texture.getTimestamp() + ", transformation " + text(transform(texture)) + ", image "
        + gl.draw(program, transform(texture)).substring(0, 8));
    surface.release();
    texture.release();
  }

  private static void openGl(OffscreenGl gl, int program) throws Exception {
    SurfaceTexture texture = new SurfaceTexture(false);  // attached to no context
    Listener listener = Listener.on(texture);
    texture.setDefaultBufferSize(32, 8);
    EGLSurface window = EGL14.eglCreateWindowSurface(gl.display, gl.config, texture, new int[] {OffscreenGl.EGL_NONE}, 0);
    int[] size = new int[2];
    EGL14.eglQuerySurface(gl.display, window, OffscreenGl.EGL_WIDTH, size, 0);
    EGL14.eglQuerySurface(gl.display, window, OffscreenGl.EGL_HEIGHT, size, 1);
    EGL14.eglMakeCurrent(gl.display, window, window, gl.context);
    OffscreenGl.clearQuadrants(32, 8, COLORS);
    boolean timed = EGLExt.eglPresentationTimeANDROID(gl.display, window, 123_456_789L);
    boolean swapped = EGL14.eglSwapBuffers(gl.display, window);
    gl.makeCurrent();
    int calls = listener.await(1);
    String detached = thrown(texture::updateTexImage);
    int first = OffscreenGl.texture();
    texture.attachToGLContext(first);
    texture.updateTexImage();
    System.out.println("OpenGL : fenêtre " + size[0] + "x" + size[1] + ", heure donnée " + timed + ", échangée " + swapped + ", appels "
        + calls + ", sans contexte " + detached + ", heure " + texture.getTimestamp() + ", image " + gl.draw(program, transform(texture)));
    texture.detachFromGLContext();
    boolean kept = GLES20.glIsTexture(first);
    String twice = thrown(texture::detachFromGLContext);
    int second = OffscreenGl.texture();
    texture.attachToGLContext(second);
    System.out.println("détachée : texture gardée " + kept + ", deux fois " + twice + ", rattachée " + gl.draw(program, transform(texture))
        + ", deux fois " + thrown(() -> texture.attachToGLContext(second)));
    EGL14.eglDestroySurface(gl.display, window);
    texture.release();
  }

  /** Images of an ImageWriter: RGBA quadrants, whole then the right half alone, and one of YUV planes. */
  private static void written(OffscreenGl gl, int program) throws Exception {
    SurfaceTexture texture = new SurfaceTexture(OffscreenGl.texture());
    Listener listener = Listener.on(texture);
    texture.setDefaultBufferSize(16, 16);
    Surface surface = new Surface(texture);
    StringBuilder line = new StringBuilder("ImageWriter :");
    try (ImageWriter writer = ImageWriter.newInstance(surface, 1)) {
      line.append(" format 0x").append(Integer.toHexString(writer.getFormat())).append(' ').append(writer.getWidth()).append('x').append(writer.getHeight());
      for (int i = 0; i < 2; ++i) {
        Image image = writer.dequeueInputImage();
        Image.Plane plane = image.getPlanes()[0];
        for (int y = 0; y < 16; ++y) {
          for (int x = 0; x < 16; ++x) {
            int argb = COLORS[y / 8 * 2 + x / 8];
            plane.getBuffer().putInt(y * plane.getRowStride() + x * 4, argb & 0xFF00FF00 | argb << 16 & 0xFF0000 | argb >> 16 & 0xFF);
          }
        }
        image.setTimestamp(1000 + i);
        if (i == 1) image.setCropRect(new Rect(8, 0, 16, 16));
        writer.queueInputImage(image);
        listener.await(i + 1);
        texture.updateTexImage();
        line.append(i == 0 ? ", image " : ", moitié droite ").append(gl.draw(program, transform(texture))).append(" heure ").append(texture.getTimestamp());
      }
    }
    try (ImageWriter writer = ImageWriter.newInstance(surface, 1, 0x23 /* YUV_420_888 */)) {
      Image image = writer.dequeueInputImage();
      int[] red = {0x4C, 0x55, 0xFF};
      for (int p = 0; p < 3; ++p) {
        java.nio.ByteBuffer b = image.getPlanes()[p].getBuffer();
        for (int i = 0; i < b.capacity(); ++i) b.put(i, (byte) red[p]);
      }
      writer.queueInputImage(image);
      listener.await(3);
      texture.updateTexImage();
      line.append(", YUV ").append(gl.draw(program, transform(texture)).substring(0, 8));
    }
    System.out.println(line);
    surface.release();
    texture.release();
  }

  private static void errors(OffscreenGl gl) throws Exception {
    SurfaceTexture texture = new SurfaceTexture(OffscreenGl.texture());
    // What a video player asks of its surface: the display's frame rate (FIXED_SOURCE; AT_LEAST, only if seamless), then
    // values out of range; how a buffer of another size is shown; whether its frames wait.
    Surface asked = new Surface(texture);
    asked.setFrameRate(59.94f, 1);
    asked.setFrameRate(0f, 2, 0);
    asked.setScalingMode(2);
    System.out.println("fréquence : " + thrown(() -> asked.setFrameRate(-1f, 0)) + ", " + thrown(() -> asked.setFrameRate(Float.NaN, 0)) + ", "
        + thrown(() -> asked.setFrameRate(30f, 3)) + ", " + thrown(() -> asked.setFrameRate(30f, 0, 2)) + " ; échelle "
        + thrown(() -> asked.setScalingMode(4)) + " ; en retard " + asked.isConsumerRunningBehind());
    asked.release();
    texture.updateTexImage();
    gl.makeNothingCurrent();
    String nothing = thrown(texture::updateTexImage);
    gl.makeCurrent();
    // One unit holds one texture: the image is bound to the active one.
    GLES20.glActiveTexture(GL_TEXTURE1);
    texture.updateTexImage();
    boolean active = integer(GL_TEXTURE_BINDING_EXTERNAL_OES) != 0;
    GLES20.glActiveTexture(GL_TEXTURE0);
    boolean before = texture.isReleased();
    texture.release();
    System.out.println("sans contexte courant : " + nothing + " ; unité 1 " + active + " ; rendue " + before + " " + texture.isReleased() + " : "
        + thrown(texture::updateTexImage) + ", " + thrown(texture::releaseTexImage) + ", " + thrown(() -> texture.attachToGLContext(5)) + ", "
        + thrown(() -> texture.getTransformMatrix(new float[15])));
    Surface surface = new Surface(texture);
    EGLSurface window = EGL14.eglCreateWindowSurface(gl.display, gl.config, texture, new int[] {OffscreenGl.EGL_NONE}, 0);
    System.out.println("surface d'une texture rendue : canevas " + thrown(() -> surface.lockCanvas(null)) + ", fenêtre EGL "
        + !EGL14.EGL_NO_SURFACE.equals(window) + ", eglGetError 0x" + Integer.toHexString(EGL14.eglGetError()));
  }

  /** The clip into a SurfaceTexture that takes each picture: none may be dropped. */
  private static void video(OffscreenGl gl, int program, int rotation) throws Exception {
    SurfaceTexture texture = new SurfaceTexture(OffscreenGl.texture());
    Listener listener = Listener.on(texture);
    Surface surface = new Surface(texture);
    MediaCodec codec = MediaCodec.createDecoderByType("video/avc");
    MediaFormat format = VideoClip.format();
    format.setInteger("allow-frame-drop", 0);
    format.setInteger("rotation-degrees", rotation);
    codec.configure(format, surface, null, 0);
    codec.start();
    List<byte[]> units = VideoClip.accessUnits();
    MediaCodec.BufferInfo info = new MediaCodec.BufferInfo();
    int fed = 0, given = 0;
    boolean ended = false;
    while (!ended) {
      if (fed <= units.size()) {
        int in = codec.dequeueInputBuffer(10_000);
        if (in >= 0) {
          byte[] unit = fed < units.size() ? units.get(fed) : new byte[0];
          codec.getInputBuffer(in).put(unit);
          codec.queueInputBuffer(in, 0, unit.length, fed * 100_000L, fed < units.size() ? 0 : 4 /* BUFFER_FLAG_END_OF_STREAM */);
          ++fed;
        }
      }
      int out = codec.dequeueOutputBuffer(info, 10_000);
      if (out == -2 /* INFO_OUTPUT_FORMAT_CHANGED */ && given == 0) System.out.println("vidéo : " + VideoClip.describe(codec.getOutputFormat()));
      if (out < 0) continue;
      ended = (info.flags & 4) != 0;
      if (info.size > 0) ++given;
      codec.releaseOutputBuffer(out, info.size > 0);
    }
    StringBuilder line = new StringBuilder("vidéo, rotation " + rotation + " :");
    for (int i = 0; i < given; ++i) {
      listener.await(i + 1);
      texture.updateTexImage();
      line.append(i == 0 ? " " : " ; ").append(texture.getTimestamp() / 1_000_000).append(" ms ").append(gl.draw(program, transform(texture)));
    }
    line.append(" ; transformation ").append(text(transform(texture))).append(", espace 0x").append(Integer.toHexString(texture.getDataSpace()));
    System.out.println(line);
    codec.stop();
    codec.release();
    surface.release();
    texture.release();
  }
}
