package aa.host;

import android.graphics.SurfaceTexture;
import android.media.MediaCodec;
import android.opengl.EGL14;
import android.opengl.EGLSurface;
import android.opengl.GLES20;
import android.os.Handler;
import android.os.HandlerThread;
import android.view.Surface;
import android.view.SurfaceHolder;
import java.util.List;

/**
 * A video drawn by the application's OpenGL ES (e2e process-video-texture), in platform-demo's
 * process, as a player with effects or a camera preview does: MediaCodec into a SurfaceTexture,
 * whose onFrameAvailable makes a rendering thread take the picture (updateTexImage) and draw it as an
 * external texture over the whole SurfaceView. The last picture stays on the screen. Skipped
 * without an OpenGL driver or an H.264 decoder.
 */
public final class VideoTextureProbe implements SurfaceHolder.Callback, SurfaceTexture.OnFrameAvailableListener {
  private final HandlerThread renderer = new HandlerThread("rendu");
  private Handler handler;
  private OffscreenGl gl;
  private EGLSurface window;
  private SurfaceTexture texture;
  private int program, width, height, drawn;

  private VideoTextureProbe() {}

  /** ProcessLauncher --probe: false leaves the application running. */
  public static Object run(Object application) throws Exception {
    if (EGL14.eglGetDisplay(0).equals(EGL14.EGL_NO_DISPLAY) || !VideoClip.decoderAvailable()) {
      System.out.println("[SKIP] pas de pilote OpenGL ou pas de décodeur H.264 (Media Foundation)");
      return Boolean.TRUE;
    }
    VideoTextureProbe probe = new VideoTextureProbe();
    probe.renderer.start();
    probe.handler = new Handler(probe.renderer.getLooper());
    VideoProbe.show(probe);
    return Boolean.FALSE;
  }

  @Override
  public void surfaceCreated(SurfaceHolder holder) {}

  @Override
  public void surfaceChanged(SurfaceHolder holder, int format, int w, int h) {
    if (width != 0) return;
    width = w;
    height = h;
    Surface surface = holder.getSurface();
    handler.post(() -> start(surface));
  }

  @Override
  public void surfaceDestroyed(SurfaceHolder holder) {}

  private void start(Surface surface) {
    gl = OffscreenGl.create(4);
    window = EGL14.eglCreateWindowSurface(gl.display, gl.config, surface, new int[] {OffscreenGl.EGL_NONE}, 0);
    EGL14.eglMakeCurrent(gl.display, window, window, gl.context);
    program = OffscreenGl.program(false);
    texture = new SurfaceTexture(OffscreenGl.texture());
    texture.setOnFrameAvailableListener(this, handler);
    new Thread(this::decode, "décodage").start();
  }

  /** Pictures given 50 ms apart, so that the renderer sees each of them. */
  private void decode() {
    try {
      Surface surface = new Surface(texture);
      MediaCodec codec = MediaCodec.createDecoderByType("video/avc");
      codec.configure(VideoClip.format(), surface, null, 0);
      codec.start();
      List<byte[]> units = VideoClip.accessUnits();
      MediaCodec.BufferInfo info = new MediaCodec.BufferInfo();
      int fed = 0;
      do {
        int in = fed <= units.size() ? codec.dequeueInputBuffer(10_000) : -1;
        if (in >= 0) {
          byte[] unit = fed < units.size() ? units.get(fed) : new byte[0];
          codec.getInputBuffer(in).put(unit);
          codec.queueInputBuffer(in, 0, unit.length, fed * 100_000L, fed < units.size() ? 0 : 4 /* BUFFER_FLAG_END_OF_STREAM */);
          ++fed;
        }
        int out = codec.dequeueOutputBuffer(info, 10_000);
        if (out < 0) {
          info.flags = 0;
          continue;
        }
        codec.releaseOutputBuffer(out, info.size > 0);
        Thread.sleep(50);
      } while ((info.flags & 4) == 0);
      codec.stop();
      codec.release();
      surface.release();
    } catch (java.io.IOException | InterruptedException e) {
      throw new IllegalStateException(e);
    }
  }

  @Override
  public void onFrameAvailable(SurfaceTexture surfaceTexture) {
    texture.updateTexImage();
    float[] transform = new float[16];
    texture.getTransformMatrix(transform);
    gl.draw(program, transform, width, height);
    boolean swapped = EGL14.eglSwapBuffers(gl.display, window);
    ++drawn;
    if (texture.getTimestamp() < 200_000_000L) return;
    System.out.println("vidéo : " + (drawn > 1 ? "plusieurs images dessinées" : "une image dessinée") + " dans " + width + "x" + height
        + ", dernière à " + texture.getTimestamp() / 1_000_000 + " ms, échangée " + swapped + ", glGetError 0x"
        + Integer.toHexString(GLES20.glGetError()));
  }
}
