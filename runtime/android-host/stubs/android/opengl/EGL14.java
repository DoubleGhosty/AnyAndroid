package android.opengl;

// Declaration of the framework class for javac only (see ../../../README.md).
public class EGL14 {
  public static EGLDisplay EGL_NO_DISPLAY;
  public static EGLContext EGL_NO_CONTEXT;
  public static EGLSurface EGL_NO_SURFACE;

  public static native EGLDisplay eglGetDisplay(int display_id);

  public static native boolean eglInitialize(EGLDisplay dpy, int[] major, int majorOffset, int[] minor, int minorOffset);

  public static native boolean eglChooseConfig(EGLDisplay dpy, int[] attrib_list, int attrib_listOffset,
      EGLConfig[] configs, int configsOffset, int config_size, int[] num_config, int num_configOffset);

  public static native EGLContext eglCreateContext(EGLDisplay dpy, EGLConfig config, EGLContext share_context,
      int[] attrib_list, int offset);

  public static native EGLSurface eglCreatePbufferSurface(EGLDisplay dpy, EGLConfig config, int[] attrib_list, int offset);

  public static EGLSurface eglCreateWindowSurface(EGLDisplay dpy, EGLConfig config, Object win, int[] attrib_list, int offset) {
    throw new RuntimeException("stub");
  }

  public static native boolean eglMakeCurrent(EGLDisplay dpy, EGLSurface draw, EGLSurface read, EGLContext ctx);

  public static native boolean eglQuerySurface(EGLDisplay dpy, EGLSurface surface, int attribute, int[] value, int offset);

  public static native boolean eglSwapBuffers(EGLDisplay dpy, EGLSurface surface);

  public static native boolean eglDestroySurface(EGLDisplay dpy, EGLSurface surface);

  public static native int eglGetError();
}
