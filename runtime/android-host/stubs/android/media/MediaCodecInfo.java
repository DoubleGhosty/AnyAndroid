package android.media;

import android.util.Range;

public final class MediaCodecInfo {
  public final String getName() {
    throw new RuntimeException("stub");
  }

  public final boolean isEncoder() {
    throw new RuntimeException("stub");
  }

  public final boolean isSoftwareOnly() {
    throw new RuntimeException("stub");
  }

  public final String[] getSupportedTypes() {
    throw new RuntimeException("stub");
  }

  public final CodecCapabilities getCapabilitiesForType(String type) {
    throw new RuntimeException("stub");
  }

  public static final class CodecCapabilities {
    public int[] colorFormats;
    public CodecProfileLevel[] profileLevels;

    public AudioCapabilities getAudioCapabilities() {
      throw new RuntimeException("stub");
    }

    public VideoCapabilities getVideoCapabilities() {
      throw new RuntimeException("stub");
    }

    public EncoderCapabilities getEncoderCapabilities() {
      throw new RuntimeException("stub");
    }

    public final boolean isFormatSupported(MediaFormat format) {
      throw new RuntimeException("stub");
    }
  }

  public static final class CodecProfileLevel {
    public int profile;
    public int level;
  }

  public static final class VideoCapabilities {
    public Range<Integer> getBitrateRange() {
      throw new RuntimeException("stub");
    }

    public Range<Integer> getSupportedWidths() {
      throw new RuntimeException("stub");
    }

    public Range<Integer> getSupportedHeights() {
      throw new RuntimeException("stub");
    }

    public boolean isSizeSupported(int width, int height) {
      throw new RuntimeException("stub");
    }
  }

  public static final class EncoderCapabilities {
    public boolean isBitrateModeSupported(int mode) {
      throw new RuntimeException("stub");
    }
  }

  public static final class AudioCapabilities {
    public Range<Integer> getBitrateRange() {
      throw new RuntimeException("stub");
    }

    public int[] getSupportedSampleRates() {
      throw new RuntimeException("stub");
    }

    public int getMaxInputChannelCount() {
      throw new RuntimeException("stub");
    }
  }
}
