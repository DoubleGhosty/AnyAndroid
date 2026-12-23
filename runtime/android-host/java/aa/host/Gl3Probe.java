package aa.host;

import java.lang.reflect.Method;
import java.lang.reflect.Proxy;
import java.nio.ByteBuffer;
import java.nio.ByteOrder;

/**
 * OpenGL ES 3.0 through the real framework (ADR-014, GL2; e2e process-gl-texture), in
 * platform-demo's process once its activity is in the foreground (ProcessLauncher --probe): a
 * GLSurfaceView of GLES 3.0 draws a full-screen quad textured with a 2x2 Bitmap (red, green, blue,
 * white; nearest filtering) uploaded by GLUtils.texImage2D; the quad's vertices are written into a
 * buffer object through glMapBufferRange and read by a vertex array object; the shaders are
 * "#version 300 es". One line: the frames drawn, glGetStringi(GL_EXTENSIONS, 0), the link status,
 * glGetError. Skipped without an OpenGL driver, as GlProbe.
 */
public final class Gl3Probe {
  private Gl3Probe() {}

  private static final int GL_COLOR_BUFFER_BIT = 0x4000, GL_TRIANGLE_STRIP = 5, GL_FLOAT = 0x1406,
      GL_VERTEX_SHADER = 0x8B31, GL_FRAGMENT_SHADER = 0x8B30, GL_LINK_STATUS = 0x8B82, GL_ARRAY_BUFFER = 0x8892,
      GL_STATIC_DRAW = 0x88E4, GL_MAP_WRITE_BIT = 0x2, GL_TEXTURE_2D = 0xDE1, GL_TEXTURE_MIN_FILTER = 0x2801,
      GL_TEXTURE_MAG_FILTER = 0x2800, GL_NEAREST = 0x2600, GL_EXTENSIONS = 0x1F03;

  private static Class<?> gles;
  private static int frames;
  private static String report = "";

  private static Object gl(String name, Object... args) throws ReflectiveOperationException {
    for (Method m : gles.getMethods()) {
      if (!m.getName().equals(name) || m.getParameterCount() != args.length) continue;
      Class<?>[] types = m.getParameterTypes();
      boolean fits = true;
      for (int i = 0; i < types.length && fits; i++) {
        Object a = args[i];
        if (types[i] == int.class) fits = a instanceof Integer;
        else if (types[i] == float.class) fits = a instanceof Float;
        else if (types[i] == boolean.class) fits = a instanceof Boolean;
        else if (types[i] == int[].class) fits = a instanceof int[];
        else fits = a == null || types[i].isInstance(a);
      }
      if (fits) return m.invoke(null, args);
    }
    throw new NoSuchMethodException(name);
  }

  private static int shader(int type, String source) throws ReflectiveOperationException {
    int s = (Integer) gl("glCreateShader", type);
    gl("glShaderSource", s, source);
    gl("glCompileShader", s);
    String log = (String) gl("glGetShaderInfoLog", s);
    if (log != null && log.contains("rror")) report += " shader : " + log.trim();
    return s;
  }

  /** ProcessLauncher --probe: false keeps the application running (its GLThread draws). */
  public static Object run(Object application) throws Exception {
    Class<?> egl10 = Class.forName("javax.microedition.khronos.egl.EGL10");
    Object egl = Reflect.callStatic(Class.forName("javax.microedition.khronos.egl.EGLContext"), "getEGL");
    Object display = Reflect.call(egl, "eglGetDisplay", Reflect.getStatic(egl10, "EGL_DEFAULT_DISPLAY"));
    if (display.equals(Reflect.getStatic(egl10, "EGL_NO_DISPLAY"))) {
      System.out.println("gl3 : [SKIP] pas de pilote OpenGL : EGL_NO_DISPLAY");
      return Boolean.TRUE;
    }
    gles = Class.forName("android.opengl.GLES30");
    Object thread = Reflect.callStatic(Class.forName("android.app.ActivityThread"), "currentActivityThread");
    Object record = ((java.util.Map<?, ?>) Reflect.get(thread, "mActivities")).values().iterator().next();
    Object activity = Reflect.get(record, "activity");
    Class<?> viewClass = Class.forName("android.opengl.GLSurfaceView");
    Object view = viewClass.getConstructor(Class.forName("android.content.Context")).newInstance(activity);
    viewClass.getMethod("setEGLContextClientVersion", int.class).invoke(view, 3);
    // The texture: 2x2 pixels, red and green on the top row, blue and white below.
    Class<?> bitmapClass = Class.forName("android.graphics.Bitmap");
    Class<?> configClass = Class.forName("android.graphics.Bitmap$Config");
    Object bitmap = bitmapClass.getMethod("createBitmap", int.class, int.class, configClass)
        .invoke(null, 2, 2, Enum.valueOf((Class) configClass, "ARGB_8888"));
    Method setPixel = bitmapClass.getMethod("setPixel", int.class, int.class, int.class);
    setPixel.invoke(bitmap, 0, 0, 0xFFFF0000);
    setPixel.invoke(bitmap, 1, 0, 0xFF00FF00);
    setPixel.invoke(bitmap, 0, 1, 0xFF0000FF);
    setPixel.invoke(bitmap, 1, 1, 0xFFFFFFFF);
    Class<?> rendererType = Class.forName("android.opengl.GLSurfaceView$Renderer");
    int[] state = new int[3];  // program, vertex array, texture
    Object renderer = Proxy.newProxyInstance(Gl3Probe.class.getClassLoader(), new Class<?>[] {rendererType},
        (proxy, method, a) -> {
          try {
            render(method.getName(), a, bitmap, state);
          } catch (Throwable t) {
            Throwable c = t instanceof java.lang.reflect.InvocationTargetException && t.getCause() != null ? t.getCause() : t;
            System.out.println("gl3 : échec dans " + method.getName() + " : " + c);
            throw t;
          }
          return null;
        });
    viewClass.getMethod("setRenderer", rendererType).invoke(view, renderer);
    activity.getClass().getMethod("setContentView", Class.forName("android.view.View")).invoke(activity, view);
    return Boolean.FALSE;
  }

  private static void render(String name, Object[] a, Object bitmap, int[] state) throws Exception {
    switch (name) {
      case "onSurfaceCreated": {
        int vs = shader(GL_VERTEX_SHADER, "#version 300 es\nlayout(location = 0) in vec2 position;\nout vec2 uv;\n"
            + "void main() { uv = vec2(position.x * 0.5 + 0.5, 0.5 - position.y * 0.5); gl_Position = vec4(position, 0.0, 1.0); }\n");
        int fs = shader(GL_FRAGMENT_SHADER, "#version 300 es\nprecision mediump float;\nin vec2 uv;\nuniform sampler2D image;\n"
            + "out vec4 color;\nvoid main() { color = texture(image, uv); }\n");
        int p = (Integer) gl("glCreateProgram");
        gl("glAttachShader", p, vs);
        gl("glAttachShader", p, fs);
        gl("glLinkProgram", p);
        int[] ok = new int[1];
        gl("glGetProgramiv", p, GL_LINK_STATUS, ok, 0);
        report += ok[0] != 0 ? " programme lié" : " édition de liens refusée : " + gl("glGetProgramInfoLog", p);
        state[0] = p;
        int[] ids = new int[1];
        gl("glGenVertexArrays", 1, ids, 0);
        state[1] = ids[0];
        gl("glBindVertexArray", ids[0]);
        gl("glGenBuffers", 1, ids, 0);
        gl("glBindBuffer", GL_ARRAY_BUFFER, ids[0]);
        gl("glBufferData", GL_ARRAY_BUFFER, 32, null, GL_STATIC_DRAW);
        ByteBuffer mapped = (ByteBuffer) gl("glMapBufferRange", GL_ARRAY_BUFFER, 0, 32, GL_MAP_WRITE_BIT);
        mapped.order(ByteOrder.nativeOrder());
        for (float v : new float[] {-1f, -1f, 1f, -1f, -1f, 1f, 1f, 1f}) mapped.putFloat(v);
        report += (Boolean) gl("glUnmapBuffer", GL_ARRAY_BUFFER) ? " tampon projeté" : " glUnmapBuffer false";
        gl("glVertexAttribPointer", 0, 2, GL_FLOAT, false, 0, 0);
        gl("glEnableVertexAttribArray", 0);
        gl("glGenTextures", 1, ids, 0);
        state[2] = ids[0];
        gl("glBindTexture", GL_TEXTURE_2D, ids[0]);
        gl("glTexParameteri", GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_NEAREST);
        gl("glTexParameteri", GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_NEAREST);
        Class.forName("android.opengl.GLUtils").getMethod("texImage2D", int.class, int.class, Class.forName("android.graphics.Bitmap"), int.class)
            .invoke(null, GL_TEXTURE_2D, 0, bitmap, 0);
        return;
      }
      case "onSurfaceChanged":
        gl("glViewport", 0, 0, a[1], a[2]);
        return;
      case "onDrawFrame":
        gl("glClearColor", 0f, 0f, 0f, 1f);
        gl("glClear", GL_COLOR_BUFFER_BIT);
        gl("glUseProgram", state[0]);
        gl("glBindVertexArray", state[1]);
        gl("glBindTexture", GL_TEXTURE_2D, state[2]);
        gl("glDrawArrays", GL_TRIANGLE_STRIP, 0, 4);
        if (++frames == 3) {
          System.out.println("gl3 : " + gl("glGetString", 0x1F02) + " ; première extension " + gl("glGetStringi", GL_EXTENSIONS, 0)
              + " ;" + report + " ; glGetError " + gl("glGetError"));
        }
        return;
      default:
    }
  }
}
