package aa.host;

import java.lang.ref.WeakReference;
import java.nio.ByteBuffer;
import java.nio.ByteOrder;
import java.nio.FloatBuffer;
import java.nio.IntBuffer;
import java.nio.ShortBuffer;

/**
 * What an application relies on around OpenGL ES calls, on 8x8 pbuffers (ADR-014; e2e
 * process-gl-checks), in platform-demo's process: EGL 1.5 fences (made, waited for by a thread
 * without a context, destroyed) and the errors around them; EGLExt; the sizes AOSP's bindings
 * check, with their exceptions and messages; names of several values read into a buffer; the buffer
 * of the vertices in use, kept from the collector until the next one; the vertex arrays of OpenGL ES 1.x.
 * One line for each group. Skipped without an OpenGL driver.
 */
public final class GlChecksProbe {
  private GlChecksProbe() {}

  private static final int EGL_NONE = 0x3038, EGL_EXTENSIONS = 0x3055, EGL_WIDTH = 0x3057, EGL_HEIGHT = 0x3056,
      EGL_SURFACE_TYPE = 0x3033, EGL_PBUFFER_BIT = 1, EGL_ALPHA_SIZE = 0x3021, EGL_CONTEXT_CLIENT_VERSION = 0x3098,
      EGL_SYNC_FENCE = 0x30F9, EGL_SYNC_STATUS = 0x30F1, EGL_SYNC_TYPE = 0x30F7, EGL_SYNC_CONDITION = 0x30F8,
      EGL_PLATFORM_ANDROID = 0x3141;
  private static final int GL_VIEWPORT = 0x0BA2, GL_MAX_VIEWPORT_DIMS = 0x0D3A, GL_COLOR_BUFFER_BIT = 0x4000, GL_FLOAT = 0x1406,
      GL_TRIANGLE_STRIP = 5, GL_TRIANGLES = 4, GL_UNSIGNED_SHORT = 0x1403, GL_VERTEX_SHADER = 0x8B31, GL_FRAGMENT_SHADER = 0x8B30,
      GL_RGBA = 0x1908, GL_UNSIGNED_BYTE = 0x1401, GL_VERTEX_ARRAY = 0x8074, GL_COLOR_ARRAY = 0x8076;

  private static Class<?> egl14, egl15, eglExt, gles20, gles10;

  private interface Call {
    void run() throws Exception;
  }

  /** What the call throws: the exception's simple name and message, or "rien". */
  private static String thrown(Call call) throws Exception {
    try {
      call.run();
      return "rien";
    } catch (RuntimeException e) {
      return e.getClass().getSimpleName() + "(" + e.getMessage() + ")";
    }
  }

  private static Object gl(String name, Object... args) {
    return Reflect.callStatic(gles20, name, args);
  }

  private static String error() {
    return "0x" + Integer.toHexString((Integer) Reflect.callStatic(egl14, "eglGetError"));
  }

  private static ByteBuffer direct(int bytes) {
    return ByteBuffer.allocateDirect(bytes).order(ByteOrder.nativeOrder());
  }

  private static FloatBuffer floats(float... values) {
    FloatBuffer b = direct(values.length * 4).asFloatBuffer();
    b.put(values).position(0);
    return b;
  }

  /** The pixel at the middle of the pbuffer, read by GLES20 or GLES10. */
  private static String pixel(Class<?> api) {
    ByteBuffer p = direct(4);
    Reflect.callStatic(api, "glReadPixels", 4, 4, 1, 1, GL_RGBA, GL_UNSIGNED_BYTE, p);
    return String.format("%02X%02X%02X%02X", p.get(0), p.get(1), p.get(2), p.get(3));
  }

  /** ProcessLauncher --probe: true ends the application. */
  public static Object run(Object application) throws Exception {
    egl14 = Class.forName("android.opengl.EGL14");
    egl15 = Class.forName("android.opengl.EGL15");
    eglExt = Class.forName("android.opengl.EGLExt");
    gles20 = Class.forName("android.opengl.GLES20");
    gles10 = Class.forName("android.opengl.GLES10");
    Object display = Reflect.callStatic(egl15, "eglGetPlatformDisplay", EGL_PLATFORM_ANDROID, 0L, new long[] {EGL_NONE}, 0);
    if (display.equals(Reflect.getStatic(egl14, "EGL_NO_DISPLAY"))) {
      System.out.println("gl-checks : [SKIP] pas de pilote OpenGL : EGL_NO_DISPLAY");
      return Boolean.TRUE;
    }
    Reflect.callStatic(egl14, "eglInitialize", display, new int[1], 0, new int[1], 0);
    Object[] configs = (Object[]) java.lang.reflect.Array.newInstance(Class.forName("android.opengl.EGLConfig"), 1);
    Reflect.callStatic(egl14, "eglChooseConfig", display, new int[] {EGL_SURFACE_TYPE, EGL_PBUFFER_BIT, EGL_ALPHA_SIZE, 8, EGL_NONE},
        0, configs, 0, 1, new int[1], 0);
    Object pbuffer = Reflect.callStatic(egl14, "eglCreatePbufferSurface", display, configs[0],
        new int[] {EGL_WIDTH, 8, EGL_HEIGHT, 8, EGL_NONE}, 0);
    fences(display, configs[0], pbuffer);
    sizes();
    vertices();
    fixedFunction(display, configs[0], pbuffer);
    return Boolean.TRUE;
  }

  private static void makeCurrent(Object display, Object config, Object pbuffer, int version) {
    Object context = Reflect.callStatic(egl14, "eglCreateContext", display, config, Reflect.getStatic(egl14, "EGL_NO_CONTEXT"),
        new int[] {EGL_CONTEXT_CLIENT_VERSION, version, EGL_NONE}, 0);
    Reflect.callStatic(egl14, "eglMakeCurrent", display, pbuffer, pbuffer, context);
  }

  private static void fences(Object display, Object config, Object pbuffer) throws Exception {
    long[] none = {EGL_NONE};
    Object early = Reflect.callStatic(egl15, "eglCreateSync", display, EGL_SYNC_FENCE, none, 0);
    String without = Reflect.call(early, "getNativeHandle") + " " + error();
    makeCurrent(display, config, pbuffer, 2);
    String extensions = (String) Reflect.callStatic(egl14, "eglQueryString", display, EGL_EXTENSIONS);
    Object sync = Reflect.callStatic(egl15, "eglCreateSync", display, EGL_SYNC_FENCE, none, 0);
    long[] value = new long[4];
    int at = 0;
    for (int attribute : new int[] {EGL_SYNC_TYPE, EGL_SYNC_STATUS, EGL_SYNC_CONDITION}) {
      Reflect.callStatic(egl15, "eglGetSyncAttrib", display, sync, attribute, value, ++at);
    }
    int[] waited = new int[1];
    Thread waiter = new Thread(() -> waited[0] = (Integer) Reflect.callStatic(egl15, "eglClientWaitSync", display, sync, 1, -1L));
    waiter.start();
    waiter.join();
    boolean server = (Boolean) Reflect.callStatic(egl15, "eglWaitSync", display, sync, 0);
    Reflect.callStatic(egl15, "eglCreateSync", display, 0x3144, none, 0);
    String type = error();
    boolean destroyed = (Boolean) Reflect.callStatic(egl15, "eglDestroySync", display, sync);
    boolean again = (Boolean) Reflect.callStatic(egl15, "eglDestroySync", display, sync);
    String twice = again + " " + error();
    System.out.println("gl-checks barrières : " + (extensions.contains("EGL_KHR_fence_sync") && extensions.contains("EGL_ANDROID_presentation_time"))
        + ", sans contexte " + without + ", attributs " + Long.toHexString(value[1]) + " " + Long.toHexString(value[2]) + " "
        + Long.toHexString(value[3]) + ", autre fil 0x" + Integer.toHexString(waited[0]) + ", serveur " + server
        + ", type inconnu " + type + ", détruite " + destroyed + " puis " + twice);
    Object fence = Reflect.callStatic(egl15, "eglCreateSync", display, EGL_SYNC_FENCE, none, 0);
    boolean valid = (Boolean) Reflect.call(Reflect.callStatic(eglExt, "eglDupNativeFenceFDANDROID", display, fence), "isValid");
    error();
    boolean time = (Boolean) Reflect.callStatic(eglExt, "eglPresentationTimeANDROID", display, pbuffer, 1L);
    System.out.println("gl-checks EGLExt : SyncFence valide " + valid + ", heure sur un pbuffer " + time + " " + error() + ", "
        + thrown(() -> Reflect.callStatic(egl15, "eglCreateSync", display, EGL_SYNC_FENCE, none, -1)));
  }

  private static void sizes() throws Exception {
    gl("glViewport", 1, 2, 3, 4);
    IntBuffer viewport = direct(24).asIntBuffer();
    viewport.position(1);
    gl("glGetIntegerv", GL_VIEWPORT, viewport);
    int[] three = new int[3];
    int[] one = {-1, -1};
    gl("glGetIntegerv", GL_MAX_VIEWPORT_DIMS, one, 1);  // two values, room for one
    System.out.println("gl-checks valeurs : " + viewport.get(1) + viewport.get(2) + viewport.get(3) + viewport.get(4) + " suite "
        + viewport.get(5) + ", " + thrown(() -> gl("glGetIntegerv", GL_VIEWPORT, three, 0)) + ", "
        + thrown(() -> gl("glGetIntegerv", GL_VIEWPORT, IntBuffer.allocate(3))) + ", dimensions " + one[0] + " " + (one[1] > 0));
    ShortBuffer indices = direct(4).asShortBuffer();
    System.out.println("gl-checks tailles : " + thrown(() -> gl("glGenTextures", 3, new int[4], 2)) + ", "
        + thrown(() -> gl("glGenTextures", 5, IntBuffer.allocate(1))) + ", "
        + thrown(() -> gl("glUniform4fv", 0, 2, new float[7], 0)) + ", "
        + thrown(() -> gl("glGenTextures", 1, (Object) null, 0)) + ", "
        + thrown(() -> gl("glGenTextures", 1, new int[1], -1)) + ", "
        + thrown(() -> gl("glDrawElements", GL_TRIANGLES, 6, GL_UNSIGNED_SHORT, indices)) + ", glGetError " + gl("glGetError"));
  }

  private static int shader(int type, String source) {
    int s = (Integer) gl("glCreateShader", type);
    gl("glShaderSource", s, source);
    gl("glCompileShader", s);
    return s;
  }

  private static void vertices() throws Exception {
    int p = (Integer) gl("glCreateProgram");
    gl("glAttachShader", p, shader(GL_VERTEX_SHADER, "attribute vec4 position;\nvoid main() { gl_Position = position; }\n"));
    gl("glAttachShader", p, shader(GL_FRAGMENT_SHADER, "precision mediump float;\nuniform vec4 color;\nvoid main() { gl_FragColor = color; }\n"));
    gl("glBindAttribLocation", p, 0, "position");
    gl("glLinkProgram", p);
    gl("glUseProgram", p);
    gl("glUniform4fv", gl("glGetUniformLocation", p, "color"), 1, new float[] {9f, 0f, 1f, 0f, 1f}, 1);
    gl("glViewport", 0, 0, 8, 8);
    gl("glClearColor", 0f, 0f, 1f, 1f);
    gl("glClear", GL_COLOR_BUFFER_BIT);
    String heap = thrown(() -> gl("glVertexAttribPointer", 0, 2, GL_FLOAT, false, 0, FloatBuffer.allocate(8)));
    // One quad the driver reads, one nobody does: the collector takes the second only.
    WeakReference<Object> drawn = quad(true), unused = quad(false);
    gl("glEnableVertexAttribArray", 0);
    boolean collected = collect(unused);
    boolean kept = drawn.get() != null;
    gl("glDrawArrays", GL_TRIANGLE_STRIP, 0, 4);
    String pixel = pixel(gles20);
    quad(true);  // the same attribute: the first quad is of no use any more
    System.out.println("gl-checks sommets : " + heap + ", tampon sans emploi libéré " + collected + ", celui du pilote gardé " + kept
        + " " + pixel + " puis libéré " + collect(drawn) + ", glGetError " + gl("glGetError"));
  }

  /** A full-screen quad in a buffer this frame alone holds, given to the driver or not. */
  private static WeakReference<Object> quad(boolean give) {
    FloatBuffer b = floats(-1f, -1f, 1f, -1f, -1f, 1f, 1f, 1f);
    if (give) gl("glVertexAttribPointer", 0, 2, GL_FLOAT, false, 0, b);
    return new WeakReference<>(b);
  }

  /** Whether collections clear the reference (System.gc alone does not always collect). */
  private static boolean collect(WeakReference<Object> ref) {
    for (int i = 0; i < 20 && ref.get() != null; i++) {
      scrub(40, i, i, i, i, i, i);
      Runtime.getRuntime().gc();
    }
    return ref.get() == null;
  }

  /** Overwrites what earlier calls left on the stack, which the conservative collector reads. */
  private static long scrub(int depth, long a, long b, long c, long d, long e, long f) {
    long x = a + 1, y = b + 2, z = c + 3, t = d + 4;
    return depth == 0 ? x + y + z + t : scrub(depth - 1, x, y, z, t, e, f) + x + y + z + t;
  }

  private static void fixedFunction(Object display, Object config, Object pbuffer) {
    makeCurrent(display, config, pbuffer, 1);
    Reflect.callStatic(gles10, "glViewport", 0, 0, 8, 8);
    Reflect.callStatic(gles10, "glClearColor", 0f, 0f, 1f, 1f);
    Reflect.callStatic(gles10, "glClear", GL_COLOR_BUFFER_BIT);
    Reflect.callStatic(gles10, "glEnableClientState", GL_VERTEX_ARRAY);
    Reflect.callStatic(gles10, "glEnableClientState", GL_COLOR_ARRAY);
    Reflect.callStatic(gles10, "glVertexPointer", 2, GL_FLOAT, 0, floats(-1f, -1f, 1f, -1f, -1f, 1f, 1f, 1f));
    Reflect.callStatic(gles10, "glColorPointer", 4, GL_FLOAT, 0, floats(1f, 0f, 0f, 1f, 1f, 0f, 0f, 1f, 1f, 0f, 0f, 1f, 1f, 0f, 0f, 1f));
    Reflect.callStatic(gles10, "glDrawArrays", GL_TRIANGLE_STRIP, 0, 4);
    System.out.println("gl-checks ES 1.x : " + pixel(gles10) + ", glGetError " + Reflect.callStatic(gles10, "glGetError"));
  }
}
