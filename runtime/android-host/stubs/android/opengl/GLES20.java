package android.opengl;

// Declaration of the framework class for javac only (see ../../../README.md).
public class GLES20 {
  public static native void glActiveTexture(int texture);

  public static native void glAttachShader(int program, int shader);

  public static native void glBindTexture(int target, int texture);

  public static native void glClear(int mask);

  public static native void glClearColor(float red, float green, float blue, float alpha);

  public static native void glCompileShader(int shader);

  public static native int glCreateProgram();

  public static native int glCreateShader(int type);

  public static native void glDrawArrays(int mode, int first, int count);

  public static native void glEnableVertexAttribArray(int index);

  public static native void glGenTextures(int n, int[] textures, int offset);

  public static native int glGetAttribLocation(int program, String name);

  public static native int glGetError();

  public static native void glGetIntegerv(int pname, int[] params, int offset);

  public static native String glGetProgramInfoLog(int program);

  public static native void glGetProgramiv(int program, int pname, int[] params, int offset);

  public static native String glGetShaderInfoLog(int shader);

  public static native String glGetString(int name);

  public static native void glGetTexParameteriv(int target, int pname, int[] params, int offset);

  public static native int glGetUniformLocation(int program, String name);

  public static native boolean glIsTexture(int texture);

  public static native void glLinkProgram(int program);

  public static native void glPixelStorei(int pname, int param);

  public static native void glReadPixels(int x, int y, int width, int height, int format, int type, java.nio.Buffer pixels);

  public static native void glScissor(int x, int y, int width, int height);

  public static native void glEnable(int cap);

  public static native void glDisable(int cap);

  public static native void glShaderSource(int shader, String string);

  public static native void glTexParameteri(int target, int pname, int param);

  public static native void glUniformMatrix4fv(int location, int count, boolean transpose, float[] value, int offset);

  public static native void glUseProgram(int program);

  public static void glVertexAttribPointer(int indx, int size, int type, boolean normalized, int stride, java.nio.Buffer ptr) {
    throw new RuntimeException("stub");
  }

  public static native void glViewport(int x, int y, int width, int height);
}
