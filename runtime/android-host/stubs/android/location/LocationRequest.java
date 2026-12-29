package android.location;

// Declaration of the framework class for javac only (see runtime/android-host/README.md).
public final class LocationRequest {
  public long getIntervalMillis() {
    throw new RuntimeException("stub");
  }

  public int getQuality() {
    throw new RuntimeException("stub");
  }

  public long getMinUpdateIntervalMillis() {
    throw new RuntimeException("stub");
  }

  public long getMaxUpdateDelayMillis() {
    throw new RuntimeException("stub");
  }

  public float getMinUpdateDistanceMeters() {
    throw new RuntimeException("stub");
  }

  public int getMaxUpdates() {
    throw new RuntimeException("stub");
  }

  public long getDurationMillis() {
    throw new RuntimeException("stub");
  }

  public long getExpirationRealtimeMs(long startRealtimeMs) {
    throw new RuntimeException("stub");
  }

  public boolean isLowPower() {
    throw new RuntimeException("stub");
  }

  public boolean isHiddenFromAppOps() {
    throw new RuntimeException("stub");
  }

  public boolean isAdasGnssBypass() {
    throw new RuntimeException("stub");
  }

  public boolean isLocationSettingsIgnored() {
    throw new RuntimeException("stub");
  }

  public android.os.WorkSource getWorkSource() {
    throw new RuntimeException("stub");
  }

  public static final class Builder {
    public Builder(long intervalMillis) {}

    public Builder(LocationRequest locationRequest) {}

    public Builder setIntervalMillis(long intervalMillis) {
      throw new RuntimeException("stub");
    }

    public Builder setMinUpdateIntervalMillis(long minUpdateIntervalMillis) {
      throw new RuntimeException("stub");
    }

    public Builder setQuality(int quality) {
      throw new RuntimeException("stub");
    }

    public Builder setDurationMillis(long durationMillis) {
      throw new RuntimeException("stub");
    }

    public Builder setLowPower(boolean lowPower) {
      throw new RuntimeException("stub");
    }

    public Builder setLocationSettingsIgnored(boolean locationSettingsIgnored) {
      throw new RuntimeException("stub");
    }

    public LocationRequest build() {
      throw new RuntimeException("stub");
    }
  }
}
