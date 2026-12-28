package android.app.time;

public final class TimeCapabilities {
  public int getSetManualTimeCapability() {
    throw new RuntimeException("stub");
  }

  public TimeConfiguration tryApplyConfigChanges(TimeConfiguration config, TimeConfiguration requestedChanges) {
    throw new RuntimeException("stub");
  }

  public static class Builder {
    public Builder(android.os.UserHandle userHandle) {}

    public Builder setConfigureAutoDetectionEnabledCapability(int value) {
      throw new RuntimeException("stub");
    }

    public Builder setSetManualTimeCapability(int value) {
      throw new RuntimeException("stub");
    }

    public TimeCapabilities build() {
      throw new RuntimeException("stub");
    }
  }
}
