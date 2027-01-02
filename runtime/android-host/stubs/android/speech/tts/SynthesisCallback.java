package android.speech.tts;

public interface SynthesisCallback {
  int getMaxBufferSize();

  int start(int sampleRateInHz, int audioFormat, int channelCount);

  int audioAvailable(byte[] buffer, int offset, int length);

  int done();

  void error(int errorCode);

  void rangeStart(int markerInFrames, int start, int end);
}
