package android.location.provider;

// Declaration of the framework class for javac only (see runtime/android-host/README.md).
public final class ProviderProperties {
  public int getPowerUsage() {
    throw new RuntimeException("stub");
  }

  public static final class Builder {
    public Builder() {}

    public Builder setHasNetworkRequirement(boolean requiresNetwork) {
      throw new RuntimeException("stub");
    }

    public Builder setHasSatelliteRequirement(boolean requiresSatellite) {
      throw new RuntimeException("stub");
    }

    public Builder setHasAltitudeSupport(boolean supportsAltitude) {
      throw new RuntimeException("stub");
    }

    public Builder setHasSpeedSupport(boolean supportsSpeed) {
      throw new RuntimeException("stub");
    }

    public Builder setHasBearingSupport(boolean supportsBearing) {
      throw new RuntimeException("stub");
    }

    public Builder setPowerUsage(int powerUsage) {
      throw new RuntimeException("stub");
    }

    public Builder setAccuracy(int accuracy) {
      throw new RuntimeException("stub");
    }

    public ProviderProperties build() {
      throw new RuntimeException("stub");
    }
  }
}
