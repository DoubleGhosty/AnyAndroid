package android.location.provider;

// Declaration of the framework class for javac only (see runtime/android-host/README.md).
public final class ProviderRequest {
  public boolean isActive() {
    throw new RuntimeException("stub");
  }

  public long getIntervalMillis() {
    throw new RuntimeException("stub");
  }

  public int getQuality() {
    throw new RuntimeException("stub");
  }

  public static final class Builder {
    public Builder() {}

    public Builder setIntervalMillis(long intervalMillis) {
      throw new RuntimeException("stub");
    }

    public Builder setQuality(int quality) {
      throw new RuntimeException("stub");
    }

    public Builder setMaxUpdateDelayMillis(long maxUpdateDelayMillis) {
      throw new RuntimeException("stub");
    }

    public Builder setLowPower(boolean lowPower) {
      throw new RuntimeException("stub");
    }

    public ProviderRequest build() {
      throw new RuntimeException("stub");
    }
  }
}
