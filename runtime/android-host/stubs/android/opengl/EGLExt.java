package android.opengl;

// Declaration of the framework class for javac only (see ../../../README.md).
public class EGLExt {
  public static native boolean eglPresentationTimeANDROID(EGLDisplay dpy, EGLSurface sur, long time);
}
