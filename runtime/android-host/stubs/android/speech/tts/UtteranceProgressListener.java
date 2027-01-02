package android.speech.tts;

public abstract class UtteranceProgressListener {
  public UtteranceProgressListener() {}

  public abstract void onStart(String utteranceId);

  public abstract void onDone(String utteranceId);

  public abstract void onError(String utteranceId);

  public void onError(String utteranceId, int errorCode) {}

  public void onStop(String utteranceId, boolean interrupted) {}

  public void onRangeStart(String utteranceId, int start, int end, int frame) {}

  public void onBeginSynthesis(String utteranceId, int sampleRateInHz, int audioFormat, int channelCount) {}
}
