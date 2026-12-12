package aa.host.services;

import android.os.Binder;

/**
 * The "storagestats" service (StorageStatsService) of the device's internal storage, with the
 * capacities the libcore's statvfs reports (16 GiB of 4096-byte blocks, 8 GiB free): the total
 * as getTotalBytes rounds it (FileUtils.roundStorageSize), the free bytes, no cache, no quota
 * support (so no per-application statistics: zeros). Statistics of another uid need
 * PACKAGE_USAGE_STATS, as StorageStatsService.enforceStatsPermission checks.
 */
public final class StorageStatsService extends android.app.usage.IStorageStatsManager.Stub {
  private static final long TOTAL = (1L << 22) * 4096, FREE = (1L << 21) * 4096;
  private final PackageService packages;

  public StorageStatsService(PackageService packages) {
    this.packages = packages;
  }

  /** FileUtils.roundStorageSize: the next power of two of 1000-based units (32 GB for 16 GiB). */
  static long roundStorageSize(long size) {
    long val = 1, pow = 1;
    while (val * pow < size) {
      val <<= 1;
      if (val > 512) {
        val = 1;
        pow *= 1000;
      }
    }
    return val * pow;
  }

  private void enforceStats(int targetUid, String callingPackage) {
    int uid = Binder.getCallingUid();
    if (uid == 0 || uid == 1000 || uid == targetUid) return;
    if (packages.checkUidPermission("android.permission.PACKAGE_USAGE_STATS", uid) == 0) return;
    throw new SecurityException(callingPackage + " does not have android.permission.PACKAGE_USAGE_STATS");
  }

  private static Object emptyStats(String type) {
    try {
      return Class.forName(type).getConstructor().newInstance();
    } catch (ReflectiveOperationException e) {
      throw new IllegalStateException(e);
    }
  }

  public boolean isQuotaSupported(String volumeUuid, String callingPackage) {
    return false;
  }

  public boolean isReservedSupported(String volumeUuid, String callingPackage) {
    return false;
  }

  public long getTotalBytes(String volumeUuid, String callingPackage) {
    return roundStorageSize(TOTAL);
  }

  public long getFreeBytes(String volumeUuid, String callingPackage) {
    return FREE;
  }

  public long getCacheBytes(String volumeUuid, String callingPackage) {
    return 0;
  }

  public long getCacheQuotaBytes(String volumeUuid, int uid, String callingPackage) {
    return 0;
  }

  public android.app.usage.StorageStats queryStatsForPackage(String volumeUuid, String packageName, int userId,
      String callingPackage) {
    enforceStats(packages.getPackageUid(packageName, 0, userId), callingPackage);
    return (android.app.usage.StorageStats) emptyStats("android.app.usage.StorageStats");
  }

  public android.app.usage.StorageStats queryStatsForUid(String volumeUuid, int uid, String callingPackage) {
    enforceStats(uid, callingPackage);
    return (android.app.usage.StorageStats) emptyStats("android.app.usage.StorageStats");
  }

  public android.app.usage.StorageStats queryStatsForUser(String volumeUuid, int userId, String callingPackage) {
    enforceStats(-1, callingPackage);
    return (android.app.usage.StorageStats) emptyStats("android.app.usage.StorageStats");
  }

  public android.app.usage.ExternalStorageStats queryExternalStatsForUser(String volumeUuid, int userId,
      String callingPackage) {
    enforceStats(-1, callingPackage);
    return (android.app.usage.ExternalStorageStats) emptyStats("android.app.usage.ExternalStorageStats");
  }
}
