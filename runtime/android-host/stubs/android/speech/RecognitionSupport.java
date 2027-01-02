package android.speech;

import java.util.List;

// Declaration of the framework class for javac only (see runtime/android-host/README.md).
public final class RecognitionSupport {
  public List<String> getInstalledOnDeviceLanguages() {
    throw new RuntimeException("stub");
  }

  public List<String> getOnlineLanguages() {
    throw new RuntimeException("stub");
  }

  public static final class Builder {
    public Builder() {}

    public Builder setInstalledOnDeviceLanguages(List<String> value) {
      throw new RuntimeException("stub");
    }

    public RecognitionSupport build() {
      throw new RuntimeException("stub");
    }
  }
}
