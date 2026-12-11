package android.content;

public class SyncAdapterType {
  public final String authority;
  public final String accountType;

  public SyncAdapterType(String authority, String accountType, boolean userVisible, boolean supportsUploading,
      boolean isAlwaysSyncable, boolean allowParallelSyncs, String settingsActivity, String packageName) {
    this.authority = authority;
    this.accountType = accountType;
  }

  public boolean isAlwaysSyncable() {
    throw new RuntimeException("stub");
  }

  public String getPackageName() {
    throw new RuntimeException("stub");
  }
}
