package android.media;

import android.media.audiofx.AudioEffect;

public final class AudioRecordingConfiguration {
  public AudioRecordingConfiguration(int uid, int session, int source, AudioFormat clientFormat, AudioFormat devFormat,
      int patchHandle, String packageName, int clientPortId, boolean clientSilenced, int deviceSource,
      AudioEffect.Descriptor[] clientEffects, AudioEffect.Descriptor[] deviceEffects) {
    throw new RuntimeException("stub");
  }

  public static AudioRecordingConfiguration anonymizedCopy(AudioRecordingConfiguration in) {
    throw new RuntimeException("stub");
  }

  public int getClientAudioSource() {
    throw new RuntimeException("stub");
  }

  public int getClientPortId() {
    throw new RuntimeException("stub");
  }

  public int getClientUid() {
    throw new RuntimeException("stub");
  }

  public boolean isClientSilenced() {
    throw new RuntimeException("stub");
  }
}
