package android.media;

// Declaration of the framework class for javac only (see runtime/android-host/README.md).
public class CamcorderProfile {
  public int videoFrameRate;
  public int videoFrameWidth;
  public int videoFrameHeight;

  CamcorderProfile() {
    throw new RuntimeException("stub");
  }

  public static CamcorderProfile get(int quality) {
    throw new RuntimeException("stub");
  }

  public static boolean hasProfile(int quality) {
    throw new RuntimeException("stub");
  }
}
