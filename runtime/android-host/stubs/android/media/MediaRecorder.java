package android.media;

import android.content.Context;
import android.hardware.Camera;
import android.view.Surface;
import java.io.File;
import java.io.IOException;

// Declaration of the framework class for javac only (see ../../../README.md).
public class MediaRecorder {
  public MediaRecorder(Context context) {
    throw new RuntimeException("stub");
  }

  public native void setCamera(Camera c);

  public void setPreviewDisplay(Surface sv) {
    throw new RuntimeException("stub");
  }

  public void setProfile(CamcorderProfile profile) {
    throw new RuntimeException("stub");
  }

  public void setCaptureRate(double fps) {
    throw new RuntimeException("stub");
  }

  public native void setAudioSource(int audioSource) throws IllegalStateException;

  public native void setVideoSource(int videoSource) throws IllegalStateException;

  public native void setPrivacySensitive(boolean privacySensitive);

  public native boolean isPrivacySensitive();

  public native void setOutputFormat(int outputFormat) throws IllegalStateException;

  public native void setAudioEncoder(int audioEncoder) throws IllegalStateException;

  public native void setVideoEncoder(int videoEncoder) throws IllegalStateException;

  public native void setVideoSize(int width, int height) throws IllegalStateException;

  public native void setVideoFrameRate(int rate) throws IllegalStateException;

  public native void setMaxDuration(int maxDurationMs) throws IllegalArgumentException;

  public native void setMaxFileSize(long maxFilesizeBytes) throws IllegalArgumentException;

  public void setAudioSamplingRate(int samplingRate) {
    throw new RuntimeException("stub");
  }

  public void setAudioChannels(int numChannels) {
    throw new RuntimeException("stub");
  }

  public void setAudioEncodingBitRate(int bitRate) {
    throw new RuntimeException("stub");
  }

  public void setVideoEncodingBitRate(int bitRate) {
    throw new RuntimeException("stub");
  }

  public void setOrientationHint(int degrees) {
    throw new RuntimeException("stub");
  }

  public void setLocation(float latitude, float longitude) {
    throw new RuntimeException("stub");
  }

  public void setOutputFile(String path) throws IllegalStateException {
    throw new RuntimeException("stub");
  }

  public void setNextOutputFile(File file) throws IOException {
    throw new RuntimeException("stub");
  }

  public void setInputSurface(Surface surface) {
    throw new RuntimeException("stub");
  }

  public native Surface getSurface();

  public void prepare() throws IllegalStateException, IOException {
    throw new RuntimeException("stub");
  }

  public native void start() throws IllegalStateException;

  public native void pause() throws IllegalStateException;

  public native void resume() throws IllegalStateException;

  public native void stop() throws IllegalStateException;

  public native int getMaxAmplitude() throws IllegalStateException;

  public void reset() {
    throw new RuntimeException("stub");
  }

  public void release() {
    throw new RuntimeException("stub");
  }

  public void setOnInfoListener(OnInfoListener listener) {
    throw new RuntimeException("stub");
  }

  public void setOnErrorListener(OnErrorListener l) {
    throw new RuntimeException("stub");
  }

  public interface OnInfoListener {
    void onInfo(MediaRecorder mr, int what, int extra);
  }

  public interface OnErrorListener {
    void onError(MediaRecorder mr, int what, int extra);
  }

  public static final class AudioSource {
    public static final int VOICE_RECOGNITION = integer();

    /** Not a constant javac could copy into the host code. */
    private static int integer() {
      throw new RuntimeException("stub");
    }
  }
}
