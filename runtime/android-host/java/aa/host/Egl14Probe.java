package aa.host;

import java.lang.reflect.Proxy;
import java.nio.ByteBuffer;
import java.nio.ByteOrder;

/**
 * android.opengl.EGL14 driven directly, as libraries do without GLSurfaceView (ADR-014, GL2; e2e
 * process-gl-egl14), in platform-demo's process once its activity is in the foreground: the
 * default display initialised, a GLES 2 configuration chosen, a context; a 4x4 pbuffer cleared
 * green and read back by glReadPixels; then a SurfaceView's surface as a window surface, cleared
 * purple and swapped. One line: the version, the configuration's sizes, the pbuffer pixel, the
 * EGL_NO_* objects, eglGetError. Skipped without an OpenGL driver.
 */
public final class Egl14Probe {
  private Egl14Probe() {}

  private static final int EGL_NONE = 0x3038, EGL_RED_SIZE = 0x3024, EGL_GREEN_SIZE = 0x3023, EGL_BLUE_SIZE = 0x3022,
      EGL_ALPHA_SIZE = 0x3021, EGL_RENDERABLE_TYPE = 0x3040, EGL_OPENGL_ES2_BIT = 4, EGL_CONTEXT_CLIENT_VERSION = 0x3098,
      EGL_WIDTH = 0x3057, EGL_HEIGHT = 0x3056, EGL_SURFACE_TYPE = 0x3033, EGL_PBUFFER_BIT = 1, EGL_WINDOW_BIT = 4,
      GL_COLOR_BUFFER_BIT = 0x4000, GL_RGBA = 0x1908, GL_UNSIGNED_BYTE = 0x1401;

  /** ProcessLauncher --probe: false keeps the application running. */
  public static Object run(Object application) throws Exception {
    Class<?> egl = Class.forName("android.opengl.EGL14");
    Class<?> gles = Class.forName("android.opengl.GLES20");
    Class<?> displayCls = Class.forName("android.opengl.EGLDisplay");
    Class<?> configCls = Class.forName("android.opengl.EGLConfig");
    Class<?> contextCls = Class.forName("android.opengl.EGLContext");
    Class<?> surfaceCls = Class.forName("android.opengl.EGLSurface");
    Object display = egl.getMethod("eglGetDisplay", int.class).invoke(null, 0);
    Object noDisplay = egl.getField("EGL_NO_DISPLAY").get(null);
    if (display.equals(noDisplay)) {
      System.out.println("egl14 : [SKIP] pas de pilote OpenGL : EGL_NO_DISPLAY");
      return Boolean.TRUE;
    }
    int[] version = new int[2];
    egl.getMethod("eglInitialize", displayCls, int[].class, int.class, int[].class, int.class).invoke(null, display, version, 0, version, 1);
    int[] attribs = {EGL_RED_SIZE, 8, EGL_GREEN_SIZE, 8, EGL_BLUE_SIZE, 8, EGL_ALPHA_SIZE, 8,
        EGL_RENDERABLE_TYPE, EGL_OPENGL_ES2_BIT, EGL_SURFACE_TYPE, EGL_PBUFFER_BIT | EGL_WINDOW_BIT, EGL_NONE};
    Object[] configs = (Object[]) java.lang.reflect.Array.newInstance(configCls, 1);
    int[] count = new int[1];
    egl.getMethod("eglChooseConfig", displayCls, int[].class, int.class, configs.getClass(), int.class, int.class, int[].class, int.class)
        .invoke(null, display, attribs, 0, configs, 0, 1, count, 0);
    Object config = configs[0];
    int[] value = new int[1];
    StringBuilder sizes = new StringBuilder();
    for (int a : new int[] {EGL_RED_SIZE, EGL_GREEN_SIZE, EGL_BLUE_SIZE, EGL_ALPHA_SIZE}) {
      egl.getMethod("eglGetConfigAttrib", displayCls, configCls, int.class, int[].class, int.class).invoke(null, display, config, a, value, 0);
      sizes.append(value[0]);
    }
    Object noContext = egl.getField("EGL_NO_CONTEXT").get(null);
    Object context = egl.getMethod("eglCreateContext", displayCls, configCls, contextCls, int[].class, int.class)
        .invoke(null, display, config, noContext, new int[] {EGL_CONTEXT_CLIENT_VERSION, 2, EGL_NONE}, 0);
    Object pbuffer = egl.getMethod("eglCreatePbufferSurface", displayCls, configCls, int[].class, int.class)
        .invoke(null, display, config, new int[] {EGL_WIDTH, 4, EGL_HEIGHT, 4, EGL_NONE}, 0);
    egl.getMethod("eglMakeCurrent", displayCls, surfaceCls, surfaceCls, contextCls).invoke(null, display, pbuffer, pbuffer, context);
    gles.getMethod("glClearColor", float.class, float.class, float.class, float.class).invoke(null, 0f, 1f, 0f, 1f);
    gles.getMethod("glClear", int.class).invoke(null, GL_COLOR_BUFFER_BIT);
    ByteBuffer pixel = ByteBuffer.allocateDirect(4).order(ByteOrder.nativeOrder());
    gles.getMethod("glReadPixels", int.class, int.class, int.class, int.class, int.class, int.class, java.nio.Buffer.class)
        .invoke(null, 1, 1, 1, 1, GL_RGBA, GL_UNSIGNED_BYTE, pixel);
    String rgba = String.format("%02X%02X%02X%02X", pixel.get(0), pixel.get(1), pixel.get(2), pixel.get(3));
    boolean currentOk = egl.getMethod("eglGetCurrentContext").invoke(null).equals(context);
    // The window: a SurfaceView as the activity's content, drawn once its surface exists.
    Object thread = Reflect.callStatic(Class.forName("android.app.ActivityThread"), "currentActivityThread");
    Object record = ((java.util.Map<?, ?>) Reflect.get(thread, "mActivities")).values().iterator().next();
    Object activity = Reflect.get(record, "activity");
    Class<?> viewClass = Class.forName("android.view.SurfaceView");
    Object view = viewClass.getConstructor(Class.forName("android.content.Context")).newInstance(activity);
    Object holder = viewClass.getMethod("getHolder").invoke(view);
    Class<?> callbackType = Class.forName("android.view.SurfaceHolder$Callback");
    Object callback = Proxy.newProxyInstance(Egl14Probe.class.getClassLoader(), new Class<?>[] {callbackType}, (proxy, method, a) -> {
      if (!method.getName().equals("surfaceCreated")) return null;
      Object surface = a[0].getClass().getMethod("getSurface").invoke(a[0]);
      Object window = egl.getMethod("eglCreateWindowSurface", displayCls, configCls, Object.class, int[].class, int.class)
          .invoke(null, display, config, surface, new int[] {EGL_NONE}, 0);
      egl.getMethod("eglMakeCurrent", displayCls, surfaceCls, surfaceCls, contextCls).invoke(null, display, window, window, context);
      int[] width = new int[1];
      egl.getMethod("eglQuerySurface", displayCls, surfaceCls, int.class, int[].class, int.class).invoke(null, display, window, EGL_WIDTH, width, 0);
      gles.getMethod("glClearColor", float.class, float.class, float.class, float.class).invoke(null, 0.5f, 0f, 0.5f, 1f);
      gles.getMethod("glClear", int.class).invoke(null, GL_COLOR_BUFFER_BIT);
      boolean swapped = (Boolean) egl.getMethod("eglSwapBuffers", displayCls, surfaceCls).invoke(null, display, window);
      System.out.println("egl14 : EGL " + version[0] + "." + version[1] + ", configuration " + sizes + ", pbuffer " + rgba
          + ", contexte courant " + currentOk + ", fenêtre de " + width[0] + " pixels échangée " + swapped
          + ", EGL_NO_SURFACE " + egl.getField("EGL_NO_SURFACE").get(null).getClass().getSimpleName()
          + ", eglGetError 0x" + Integer.toHexString((Integer) egl.getMethod("eglGetError").invoke(null)));
      return null;
    });
    holder.getClass().getMethod("addCallback", callbackType).invoke(holder, callback);
    activity.getClass().getMethod("setContentView", Class.forName("android.view.View")).invoke(activity, view);
    return Boolean.FALSE;
  }
}
