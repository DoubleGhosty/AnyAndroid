package android.media;

public final class AudioPlaybackConfiguration {
  public static PlayerDeathMonitor sPlayerDeathMonitor;

  public interface PlayerDeathMonitor {
    void playerDeath(int piid);
  }

  public AudioPlaybackConfiguration(PlayerBase.PlayerIdCard pic, int piid, int uid, int pid) {
    throw new RuntimeException("stub");
  }

  public static AudioPlaybackConfiguration anonymizedCopy(AudioPlaybackConfiguration in) {
    throw new RuntimeException("stub");
  }

  public void init() {
    throw new RuntimeException("stub");
  }

  public AudioAttributes getAudioAttributes() {
    throw new RuntimeException("stub");
  }

  public int getClientUid() {
    throw new RuntimeException("stub");
  }

  public int getClientPid() {
    throw new RuntimeException("stub");
  }

  public int getSessionId() {
    throw new RuntimeException("stub");
  }

  public int getPlayerInterfaceId() {
    throw new RuntimeException("stub");
  }

  public int getPlayerType() {
    throw new RuntimeException("stub");
  }

  public boolean isActive() {
    throw new RuntimeException("stub");
  }

  public boolean handleAudioAttributesEvent(AudioAttributes attr) {
    throw new RuntimeException("stub");
  }

  public boolean handleSessionIdEvent(int sessionId) {
    throw new RuntimeException("stub");
  }

  public boolean handleStateEvent(int event, int[] eventValues) {
    throw new RuntimeException("stub");
  }
}
