package android.media;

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

    public final boolean isFormatSupported(MediaFormat format) {
      throw new RuntimeException("stub");
    }
  }
}
