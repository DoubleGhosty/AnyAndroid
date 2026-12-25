package aa.host;

import android.opengl.EGL14;
import android.opengl.EGLConfig;
import android.opengl.EGLContext;
import android.opengl.EGLDisplay;
import android.opengl.EGLSurface;
import android.opengl.GLES20;
import java.nio.ByteBuffer;
import java.nio.ByteOrder;
import java.nio.FloatBuffer;

/**
 * An OpenGL ES 3 context on a small pbuffer, and the drawing of an external texture through its
 * SurfaceTexture's transform, as a video player's renderer does (SurfaceTextureProbe, VideoTextureProbe).
 */
final class OffscreenGl {
  static final int EGL_NONE = 0x3038, EGL_WIDTH = 0x3057, EGL_HEIGHT = 0x3056, EGL_ALPHA_SIZE = 0x3021, EGL_SURFACE_TYPE = 0x3033,
      EGL_PBUFFER_BIT = 1, EGL_WINDOW_BIT = 4, EGL_CONTEXT_CLIENT_VERSION = 0x3098;
  static final int GL_TEXTURE_EXTERNAL_OES = 0x8D65, GL_COLOR_BUFFER_BIT = 0x4000, GL_SCISSOR_TEST = 0x0C11, GL_FLOAT = 0x1406,
      GL_TRIANGLE_STRIP = 5, GL_VERTEX_SHADER = 0x8B31, GL_FRAGMENT_SHADER = 0x8B30, GL_LINK_STATUS = 0x8B82, GL_RGBA = 0x1908,
      GL_UNSIGNED_BYTE = 0x1401;

  final int size;
  final EGLDisplay display;
  final EGLConfig config;
  final EGLContext context;
  final EGLSurface pbuffer;

  private OffscreenGl(int size, EGLDisplay display) {
    this.size = size;
    this.display = display;
    int[] version = new int[2];
    EGL14.eglInitialize(display, version, 0, version, 1);
    EGLConfig[] configs = new EGLConfig[1];
    int[] count = new int[1];
    EGL14.eglChooseConfig(display, new int[] {EGL_ALPHA_SIZE, 8, EGL_SURFACE_TYPE, EGL_PBUFFER_BIT | EGL_WINDOW_BIT, EGL_NONE}, 0,
        configs, 0, 1, count, 0);
    config = configs[0];
    context = EGL14.eglCreateContext(display, config, EGL14.EGL_NO_CONTEXT, new int[] {EGL_CONTEXT_CLIENT_VERSION, 3, EGL_NONE}, 0);
    pbuffer = EGL14.eglCreatePbufferSurface(display, config, new int[] {EGL_WIDTH, size, EGL_HEIGHT, size, EGL_NONE}, 0);
    makeCurrent();
  }

  /** Null without an OpenGL driver. */
  static OffscreenGl create(int size) {
    EGLDisplay display = EGL14.eglGetDisplay(0);
    return display.equals(EGL14.EGL_NO_DISPLAY) ? null : new OffscreenGl(size, display);
  }

  void makeCurrent() {
    EGL14.eglMakeCurrent(display, pbuffer, pbuffer, context);
  }

  void makeNothingCurrent() {
    EGL14.eglMakeCurrent(display, EGL14.EGL_NO_SURFACE, EGL14.EGL_NO_SURFACE, EGL14.EGL_NO_CONTEXT);
  }

  static int texture() {
    int[] name = new int[1];
    GLES20.glGenTextures(1, name, 0);
    return name[0];
  }

  /** Four colours cleared in the current surface: top left, top right, bottom left, bottom right. */
  static void clearQuadrants(int width, int height, int[] colors) {
    GLES20.glEnable(GL_SCISSOR_TEST);
    for (int i = 0; i < 4; ++i) {
      GLES20.glScissor(i % 2 * (width / 2), i < 2 ? height / 2 : 0, width / 2, height / 2);
      GLES20.glClearColor((colors[i] >> 16 & 255) / 255f, (colors[i] >> 8 & 255) / 255f, (colors[i] & 255) / 255f, 1);
      GLES20.glClear(GL_COLOR_BUFFER_BIT);
    }
    GLES20.glDisable(GL_SCISSOR_TEST);
  }

  /** A program that draws the external texture; its log when it does not build. */
  static int program(boolean es3) {
    String vertex = es3
        ? "#version 300 es\nin vec4 position; in vec4 coordinate; uniform mat4 transform; out vec2 at;\n"
            + "void main() { gl_Position = position; at = (transform * coordinate).xy; }\n"
        : "attribute vec4 position; attribute vec4 coordinate; uniform mat4 transform; varying vec2 at;\n"
            + "void main() { gl_Position = position; at = (transform * coordinate).xy; }\n";
    String fragment = es3
        ? "#version 300 es\n#extension GL_OES_EGL_image_external_essl3 : require\nprecision mediump float;\n"
            + "in vec2 at; uniform samplerExternalOES image; out vec4 color;\nvoid main() { color = texture(image, at); }\n"
        : "#extension GL_OES_EGL_image_external : require\nprecision mediump float;\n"
            + "varying vec2 at; uniform samplerExternalOES image;\nvoid main() { gl_FragColor = texture2D(image, at); }\n";
    int program = GLES20.glCreateProgram();
    int[] shaders = {GLES20.glCreateShader(GL_VERTEX_SHADER), GLES20.glCreateShader(GL_FRAGMENT_SHADER)};
    String[] sources = {vertex, fragment};
    String log = "";
    for (int i = 0; i < 2; ++i) {
      GLES20.glShaderSource(shaders[i], sources[i]);
      GLES20.glCompileShader(shaders[i]);
      log += GLES20.glGetShaderInfoLog(shaders[i]);
      GLES20.glAttachShader(program, shaders[i]);
    }
    GLES20.glLinkProgram(program);
    int[] linked = new int[1];
    GLES20.glGetProgramiv(program, GL_LINK_STATUS, linked, 0);
    if (linked[0] == 0) throw new IllegalStateException(log + GLES20.glGetProgramInfoLog(program));
    return program;
  }

  private static FloatBuffer floats(float... values) {
    FloatBuffer b = ByteBuffer.allocateDirect(values.length * 4).order(ByteOrder.nativeOrder()).asFloatBuffer();
    b.put(values).position(0);
    return b;
  }

  /** The external texture that is bound, over the whole surface that is current. */
  void draw(int program, float[] transform, int width, int height) {
    GLES20.glViewport(0, 0, width, height);
    GLES20.glClearColor(0, 0, 0, 0);
    GLES20.glClear(GL_COLOR_BUFFER_BIT);
    GLES20.glUseProgram(program);
    GLES20.glUniformMatrix4fv(GLES20.glGetUniformLocation(program, "transform"), 1, false, transform, 0);
    int position = GLES20.glGetAttribLocation(program, "position"), coordinate = GLES20.glGetAttribLocation(program, "coordinate");
    GLES20.glVertexAttribPointer(position, 2, GL_FLOAT, false, 0, floats(-1, -1, 1, -1, -1, 1, 1, 1));
    GLES20.glVertexAttribPointer(coordinate, 2, GL_FLOAT, false, 0, floats(0, 0, 1, 0, 0, 1, 1, 1));
    GLES20.glEnableVertexAttribArray(position);
    GLES20.glEnableVertexAttribArray(coordinate);
    GLES20.glDrawArrays(GL_TRIANGLE_STRIP, 0, 4);
  }

  /** The same over the pbuffer, and what its four quadrants then show. */
  String draw(int program, float[] transform) {
    draw(program, transform, size, size);
    int quarter = size / 4, far = size - 1 - quarter;
    return pixel(quarter, far) + " " + pixel(far, far) + " " + pixel(quarter, quarter) + " " + pixel(far, quarter);
  }

  static String pixel(int x, int y) {
    ByteBuffer b = ByteBuffer.allocateDirect(4).order(ByteOrder.nativeOrder());
    GLES20.glReadPixels(x, y, 1, 1, GL_RGBA, GL_UNSIGNED_BYTE, b);
    return String.format("%02X%02X%02X%02X", b.get(0), b.get(1), b.get(2), b.get(3));
  }
}
