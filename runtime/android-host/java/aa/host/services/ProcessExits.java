package aa.host.services;

import aa.host.Reflect;
import java.util.ArrayList;
import java.util.HashMap;
import java.util.List;
import java.util.Map;

/**
 * How the processes ended since this device started (AppExitInfoTracker of android-17.0.0_r1),
 * with the state each one left by ActivityManager.setProcessStateSummary. Kept in memory only:
 * nothing of an earlier run. The cause is not known (REASON_UNKNOWN): the system that starts the
 * processes only reports their end.
 */
final class ProcessExits {
  /** config_app_exit_info_history_list_size. */
  private static final int HISTORY_SIZE = 16;
  /** ActivityManager.RunningAppProcessInfo.IMPORTANCE_FOREGROUND. */
  private static final int IMPORTANCE_FOREGROUND = 100;

  /** mActiveAppStateSummary, by pid. */
  private final Map<Integer, byte[]> summaries = new HashMap<>();
  /** ApplicationExitInfo of each package, the last end first. */
  private final Map<String, List<Object>> byPackage = new HashMap<>();

  synchronized void setSummary(int pid, byte[] state) {
    summaries.put(pid, state);
  }

  /** handleNoteProcessDiedLocked. */
  synchronized void died(int pid, String packageName, String processName, int uid) {
    Object info = Reflect.newInstance(Reflect.type("android.app.ApplicationExitInfo"));
    Reflect.call(info, "setPid", pid);
    Reflect.call(info, "setRealUid", uid);
    Reflect.call(info, "setPackageUid", uid);
    Reflect.call(info, "setDefiningUid", uid);
    Reflect.call(info, "setProcessName", processName);
    Reflect.call(info, "setPackageName", packageName);
    Reflect.call(info, "setPackageList", (Object) new String[] {packageName});
    Reflect.call(info, "setImportance", IMPORTANCE_FOREGROUND);
    Reflect.call(info, "setTimestamp", System.currentTimeMillis());
    Reflect.call(info, "setProcessStateSummary", (Object) summaries.remove(pid));
    List<Object> list = byPackage.computeIfAbsent(packageName, k -> new ArrayList<>());
    list.add(0, info);
    if (list.size() > HISTORY_SIZE) list.remove(list.size() - 1);
  }

  /** onPackageRemoved. */
  synchronized void forget(String packageName) {
    byPackage.remove(packageName);
  }

  /** getExitInfosLocked: those of the package, of one pid (0: any), at most `max` (0: all). */
  synchronized List<Object> of(String packageName, int pid, int max) {
    List<Object> out = new ArrayList<>();
    for (Object info : byPackage.getOrDefault(packageName, new ArrayList<>())) {
      if (max > 0 && out.size() >= max) break;
      if (pid == 0 || (Integer) Reflect.call(info, "getPid") == pid) out.add(info);
    }
    return out;
  }
}
