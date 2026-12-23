package aa.host;

import java.lang.reflect.Method;
import java.lang.reflect.Proxy;
import java.nio.ByteBuffer;
import java.nio.ByteOrder;
import java.nio.FloatBuffer;

/**
 * OpenGL ES through the real framework (ADR-014, GL1; e2e process-gl-triangle), run in the
 * process of platform-demo once its activity is in the foreground (ProcessLauncher --probe): a
 * GLSurfaceView of GLES 2.0 (its EGL10 over EGLImpl, its GLThread) becomes the activity's content;
 * its renderer clears to teal and draws a red triangle with a shader without #version and
 * vertices in a direct FloatBuffer. After a few frames, one line: the frames drawn, the version
 * GLES reports, the compile and link status, glGetError. Without an OpenGL driver, EGL has no
 * display and GLSurfaceView fails as on a device without one.
 */
public final class GlProbe {
  private GlProbe() {}

  private static final int GL_COLOR_BUFFER_BIT = 0x4000, GL_TRIANGLES = 4, GL_FLOAT = 0x1406,
      GL_VERTEX_SHADER = 0x8B31, GL_FRAGMENT_SHADER = 0x8B30, GL_COMPILE_STATUS = 0x8B81, GL_LINK_STATUS = 0x8B82,
      GL_VERSION = 0x1F02;

  private static Class<?> gles;
  private static int frames;
  private static String report = "";

  private static Object gl(String name, Object... args) throws ReflectiveOperationException {
    for (Method m : gles.getMethods()) {
      if (m.getName().equals(name) && m.getParameterCount() == args.length) {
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
    }
    throw new NoSuchMethodException(name);
  }

  private static int shader(int type, String source) throws ReflectiveOperationException {
    int s = (Integer) gl("glCreateShader", type);
    gl("glShaderSource", s, source);
    gl("glCompileShader", s);
    int[] ok = new int[1];
    gl("glGetShaderiv", s, GL_COMPILE_STATUS, ok, 0);
    if (ok[0] == 0) report += " compilation refusée : " + gl("glGetShaderInfoLog", s);
    return s;
  }

  /** ProcessLauncher --probe: false keeps the application running (its GLThread draws). */
  public static Object run(Object application) throws Exception {
    // Without an OpenGL driver (Windows Server of the CI), EGL has no display: nothing to show.
    Object egl = Reflect.callStatic(Class.forName("javax.microedition.khronos.egl.EGLContext"), "getEGL");
    Object noDisplay = Reflect.getStatic(Class.forName("javax.microedition.khronos.egl.EGL10"), "EGL_NO_DISPLAY");
    Object display = Reflect.call(egl, "eglGetDisplay", Reflect.getStatic(Class.forName("javax.microedition.khronos.egl.EGL10"), "EGL_DEFAULT_DISPLAY"));
    if (display == noDisplay || display.equals(noDisplay)) {
      System.out.println("gl : [SKIP] pas de pilote OpenGL : EGL_NO_DISPLAY");
      return Boolean.TRUE;
    }
    gles = Class.forName("android.opengl.GLES20");
    Object thread = Reflect.callStatic(Class.forName("android.app.ActivityThread"), "currentActivityThread");
    Object records = Reflect.get(thread, "mActivities");
    Object record = ((java.util.Map<?, ?>) records).values().iterator().next();
    Object activity = Reflect.get(record, "activity");
    Class<?> viewClass = Class.forName("android.opengl.GLSurfaceView");
    Object view = viewClass.getConstructor(Class.forName("android.content.Context")).newInstance(activity);
    viewClass.getMethod("setEGLContextClientVersion", int.class).invoke(view, 2);
    Class<?> rendererType = Class.forName("android.opengl.GLSurfaceView$Renderer");
    float[] triangle = {0f, 0.5f, -0.5f, -0.5f, 0.5f, -0.5f};
    FloatBuffer vertices = ByteBuffer.allocateDirect(triangle.length * 4).order(ByteOrder.nativeOrder()).asFloatBuffer();
    vertices.put(triangle).position(0);
    int[] program = {0};
    Object renderer = Proxy.newProxyInstance(GlProbe.class.getClassLoader(), new Class<?>[] {rendererType},
        (proxy, method, a) -> {
          try {
            return render(method.getName(), a, vertices, program);
          } catch (Throwable t) {
            Throwable c = t instanceof java.lang.reflect.InvocationTargetException && t.getCause() != null ? t.getCause() : t;
            System.out.println("gl : échec dans " + method.getName() + " : " + c);
            throw t;
          }
        });
    viewClass.getMethod("setRenderer", rendererType).invoke(view, renderer);
    activity.getClass().getMethod("setContentView", Class.forName("android.view.View")).invoke(activity, view);
    return Boolean.FALSE;
  }

  private static Object render(String name, Object[] a, FloatBuffer vertices, int[] program) throws Exception {
          switch (name) {
            case "onSurfaceCreated": {
              int vs = shader(GL_VERTEX_SHADER, "attribute vec4 position;\nvoid main() { gl_Position = position; }\n");
              int fs = shader(GL_FRAGMENT_SHADER,
                  "precision mediump float;\nvoid main() { gl_FragColor = vec4(1.0, 0.0, 0.0, 1.0); }\n");
              int p = (Integer) gl("glCreateProgram");
              gl("glAttachShader", p, vs);
              gl("glAttachShader", p, fs);
              gl("glBindAttribLocation", p, 0, "position");
              gl("glLinkProgram", p);
              int[] ok = new int[1];
              gl("glGetProgramiv", p, GL_LINK_STATUS, ok, 0);
              report += ok[0] != 0 ? " programme lié" : " édition de liens refusée : " + gl("glGetProgramInfoLog", p);
              program[0] = p;
              return null;
            }
            case "onSurfaceChanged":
              gl("glViewport", 0, 0, a[1], a[2]);
              return null;
            case "onDrawFrame": {
              gl("glClearColor", 0f, 0.5f, 0.5f, 1f);
              gl("glClear", GL_COLOR_BUFFER_BIT);
              gl("glUseProgram", program[0]);
              gl("glVertexAttribPointer", 0, 2, GL_FLOAT, false, 0, vertices);
              gl("glEnableVertexAttribArray", 0);
              gl("glDrawArrays", GL_TRIANGLES, 0, 3);
              if (++frames == 3) {
                System.out.println("gl : " + gl("glGetString", GL_VERSION) + ";" + report + " ; glGetError "
                    + gl("glGetError"));
              }
              return null;
            }
            default:
              return null;
          }
  }
}
