package android.media;

/** Declaration of android.media.AudioDeviceCallback, whose callback PlatformProbe receives. */
public abstract class AudioDeviceCallback {
  public AudioDeviceCallback() {}

  public void onAudioDevicesAdded(AudioDeviceInfo[] addedDevices) {}
}
