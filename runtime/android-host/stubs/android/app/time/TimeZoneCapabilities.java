package android.app.time;

public final class TimeZoneCapabilities {
  public int getSetManualTimeZoneCapability() {
    throw new RuntimeException("stub");
  }

  public TimeZoneConfiguration tryApplyConfigChanges(TimeZoneConfiguration config, TimeZoneConfiguration requestedChanges) {
    throw new RuntimeException("stub");
  }

  public static class Builder {
    public Builder(android.os.UserHandle userHandle) {}

    public Builder setConfigureAutoDetectionEnabledCapability(int value) {
      throw new RuntimeException("stub");
    }

    public Builder setUseLocationEnabled(boolean value) {
      throw new RuntimeException("stub");
    }

    public Builder setConfigureGeoDetectionEnabledCapability(int value) {
      throw new RuntimeException("stub");
    }

    public Builder setSetManualTimeZoneCapability(int value) {
      throw new RuntimeException("stub");
    }

    public Builder setConfigureNotificationsEnabledCapability(int value) {
      throw new RuntimeException("stub");
    }

    public Builder setConfigureTimeZoneOffsetChangeNotificationsEnabledCapability(int value) {
      throw new RuntimeException("stub");
    }

    public TimeZoneCapabilities build() {
      throw new RuntimeException("stub");
    }
  }
}
