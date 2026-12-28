package android.media.audiopolicy;

import java.util.ArrayList;
import java.util.List;

public final class AudioProductStrategy {
  public static int getVolumeGroupIdForAudioAttributes(android.media.AudioAttributes attributes, int zoneId,
      boolean fallbackOnDefault) {
    throw new RuntimeException("stub");
  }

  public static List<AudioProductStrategy> filterNonInternalStrategies(List<AudioProductStrategy> strategies) {
    throw new RuntimeException("stub");
  }

  public static native int native_list_audio_product_strategies(ArrayList<AudioProductStrategy> strategies);
}
