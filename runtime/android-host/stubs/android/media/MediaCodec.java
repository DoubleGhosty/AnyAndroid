package android.media;

import android.os.Handler;
import android.view.Surface;
import java.nio.ByteBuffer;

public final class MediaCodec {
  public static MediaCodec createDecoderByType(String type) throws java.io.IOException {
    throw new RuntimeException("stub");
  }

  public static MediaCodec createEncoderByType(String type) throws java.io.IOException {
    throw new RuntimeException("stub");
  }

  public static Surface createPersistentInputSurface() {
    throw new RuntimeException("stub");
  }

  public static MediaCodec createByCodecName(String name) throws java.io.IOException {
    throw new RuntimeException("stub");
  }

  public void configure(MediaFormat format, Surface surface, MediaCrypto crypto, int flags) {
    throw new RuntimeException("stub");
  }

  public void setCallback(Callback cb, Handler handler) {
    throw new RuntimeException("stub");
  }

  public final void start() {
    throw new RuntimeException("stub");
  }

  public final void stop() {
    throw new RuntimeException("stub");
  }

  public final void flush() {
    throw new RuntimeException("stub");
  }

  public final void release() {
    throw new RuntimeException("stub");
  }

  public final int dequeueInputBuffer(long timeoutUs) {
    throw new RuntimeException("stub");
  }

  public ByteBuffer getInputBuffer(int index) {
    throw new RuntimeException("stub");
  }

  public ByteBuffer[] getInputBuffers() {
    throw new RuntimeException("stub");
  }

  public final void queueInputBuffer(int index, int offset, int size, long presentationTimeUs, int flags) {
    throw new RuntimeException("stub");
  }

  public final int dequeueOutputBuffer(BufferInfo info, long timeoutUs) {
    throw new RuntimeException("stub");
  }

  public ByteBuffer getOutputBuffer(int index) {
    throw new RuntimeException("stub");
  }

  public Image getInputImage(int index) {
    throw new RuntimeException("stub");
  }

  public Image getOutputImage(int index) {
    throw new RuntimeException("stub");
  }

  public ByteBuffer[] getOutputBuffers() {
    throw new RuntimeException("stub");
  }

  public final void releaseOutputBuffer(int index, boolean render) {
    throw new RuntimeException("stub");
  }

  public final void releaseOutputBuffer(int index, long renderTimestampNs) {
    throw new RuntimeException("stub");
  }

  public void setOutputSurface(Surface surface) {
    throw new RuntimeException("stub");
  }

  public final void setVideoScalingMode(int mode) {
    throw new RuntimeException("stub");
  }

  public void setOnFrameRenderedListener(OnFrameRenderedListener listener, Handler handler) {
    throw new RuntimeException("stub");
  }

  public final Surface createInputSurface() {
    throw new RuntimeException("stub");
  }

  public void setInputSurface(Surface surface) {
    throw new RuntimeException("stub");
  }

  public final void signalEndOfInputStream() {
    throw new RuntimeException("stub");
  }

  public final void setParameters(android.os.Bundle params) {
    throw new RuntimeException("stub");
  }

  public final MediaFormat getInputFormat() {
    throw new RuntimeException("stub");
  }

  public final MediaFormat getOutputFormat() {
    throw new RuntimeException("stub");
  }

  public final String getName() {
    throw new RuntimeException("stub");
  }

  public final String getCanonicalName() {
    throw new RuntimeException("stub");
  }

  public MediaCodecInfo getCodecInfo() {
    throw new RuntimeException("stub");
  }

  public interface OnFrameRenderedListener {
    void onFrameRendered(MediaCodec codec, long presentationTimeUs, long nanoTime);
  }

  public static final class BufferInfo {
    public int offset;
    public int size;
    public long presentationTimeUs;
    public int flags;

    public BufferInfo() {}
  }

  public abstract static class Callback {
    public Callback() {}

    public abstract void onInputBufferAvailable(MediaCodec codec, int index);

    public abstract void onOutputBufferAvailable(MediaCodec codec, int index, BufferInfo info);

    public abstract void onError(MediaCodec codec, CodecException e);

    public abstract void onOutputFormatChanged(MediaCodec codec, MediaFormat format);
  }

  public static final class CodecException extends IllegalStateException {
    public int getErrorCode() {
      throw new RuntimeException("stub");
    }
  }
}
