package aa.host;

import android.os.Process;
import android.system.ErrnoException;
import android.system.Os;
import android.system.OsConstants;
import java.io.BufferedReader;
import java.io.File;
import java.io.FileInputStream;
import java.io.FileReader;
import java.io.IOException;
import java.nio.charset.StandardCharsets;
import java.nio.file.Files;
import java.nio.file.Path;
import java.nio.file.Paths;
import java.util.ArrayList;
import java.util.Arrays;
import java.util.List;
import java.util.Map;
import java.util.TreeMap;
import java.util.concurrent.CountDownLatch;

/**
 * /proc and /sys as an application's Java code reads them (ProcessLauncher --probe): FileReader, File, Files and Os. Each line
 * says whether the answer agrees with what the framework says another way, never a number of the machine's.
 */
public final class ProcProbe {
  private ProcProbe() {}

  static List<String> lines(String path) throws IOException {
    List<String> all = new ArrayList<>();
    try (BufferedReader r = new BufferedReader(new FileReader(path))) {
      for (String line; (line = r.readLine()) != null; ) all.add(line);
    }
    return all;
  }

  static String text(String path) throws IOException {
    try (FileInputStream in = new FileInputStream(path)) {
      return new String(in.readAllBytes(), StandardCharsets.UTF_8);
    }
  }

  /** "key : value" lines; the first of each key. */
  static Map<String, String> values(String path) throws IOException {
    Map<String, String> all = new TreeMap<>();
    for (String line : lines(path)) {
      int colon = line.indexOf(':');
      if (colon > 0) all.putIfAbsent(line.substring(0, colon).trim(), line.substring(colon + 1).trim());
    }
    return all;
  }

  static String errno(ErrnoException e) {
    return OsConstants.errnoName(e.errno);
  }

  /** What opening, asking the rights and listing answer. */
  static String refusal(String path) {
    String read, access, java = new File(path).canRead() ? "lisible" : "illisible";
    try {
      Os.close(Os.open(path, OsConstants.O_RDONLY, 0));
      read = "ouvert";
    } catch (ErrnoException e) {
      read = errno(e);
    }
    try {
      access = Os.access(path, OsConstants.R_OK) ? "accordé" : "refusé";
    } catch (ErrnoException e) {
      access = errno(e);
    }
    String[] names = new File(path).list();
    return path + " " + read + " " + access + " " + java + (names == null ? "" : " listé");
  }

  static String processors() throws IOException {
    int count = Runtime.getRuntime().availableProcessors(), described = 0;
    for (String line : lines("/proc/cpuinfo")) if (line.startsWith("processor\t: ")) described++;
    // As applications count them: the directories that are named cpu0, cpu1...
    File[] directories = new File("/sys/devices/system/cpu/").listFiles(f -> f.getName().matches("cpu[0-9]+"));
    String range = count == 1 ? "0" : "0-" + (count - 1);
    boolean frequencies = true;
    for (int i = 0; i < count; i++) {
      String cpu = "/sys/devices/system/cpu/cpu" + i + "/cpufreq/";
      long low = Long.parseLong(text(cpu + "cpuinfo_min_freq").trim()), high = Long.parseLong(text(cpu + "cpuinfo_max_freq").trim());
      long now = Long.parseLong(text(cpu + "scaling_cur_freq").trim());
      frequencies &= 0 < low && low <= now && now <= high;
    }
    return "cpuinfo " + (described == count) + ", répertoires " + (directories.length == count) + ", possible "
        + text("/sys/devices/system/cpu/possible").trim().equals(range) + ", present " + text("/sys/devices/system/cpu/present").trim().equals(range)
        + ", fréquences " + frequencies;
  }

  static String memory() throws Exception {
    Map<String, String> m = values("/proc/meminfo");
    Class<?> debug = Class.forName("android.os.Debug");
    long[] info = new long[debug.getField("MEMINFO_COUNT").getInt(null)];
    debug.getMethod("getMemInfo", long[].class).invoke(null, (Object) info);
    return "total " + m.get("MemTotal").equals(info[0] + " kB") + ", libre " + m.get("MemFree").matches("[1-9][0-9]* kB");
  }

  static String process() throws Exception {
    int pid = Process.myPid();
    Map<String, String> status = values("/proc/self/status");
    String stat = text("/proc/" + pid + "/stat");
    String[] fields = stat.substring(stat.lastIndexOf(')') + 2).split(" ");
    String command = text("/proc/self/cmdline");
    return "nom " + status.get("Name") + ", pid " + status.get("Pid").equals("" + pid) + ", uid " + status.get("Uid").startsWith(Process.myUid() + "\t")
        + ", cmdline " + command.replace('\0', '|') + ", stat " + (fields.length + 2) + " champs " + stat.startsWith(pid + " (" + status.get("Name") + ") ")
        + ", fils " + fields[17].equals(status.get("Threads")) + ", score " + text("/proc/self/oom_score_adj").trim();
  }

  static String links() throws Exception {
    Path self = Paths.get("/proc/self");
    return "self " + Os.readlink("/proc/self").equals("" + Process.myPid()) + ", Files " + Files.readSymbolicLink(self).toString().equals("" + Process.myPid())
        + ", exe " + Os.readlink("/proc/self/exe") + ", root " + Os.readlink("/proc/self/root") + ", cwd " + new File("/proc/self/cwd").getCanonicalPath();
  }

  static String threads() throws Exception {
    CountDownLatch ready = new CountDownLatch(1), renamed = new CountDownLatch(1), named = new CountDownLatch(1), end = new CountDownLatch(1);
    int[] tid = new int[1];
    Thread t = new Thread(() -> {
      tid[0] = Process.myTid();
      ready.countDown();
      try {
        renamed.await();
        Thread.currentThread().setName("com.example.Worker");
        named.countDown();
        end.await();
      } catch (InterruptedException e) {
        // ends
      }
    }, "Écrivain");
    t.start();
    ready.await();
    String directory = "/proc/self/task/" + tid[0];
    String first = text(directory + "/comm").trim();
    renamed.countDown();
    named.await();
    String second = text("/proc/" + tid[0] + "/comm").trim();
    boolean listed = Arrays.asList(new File("/proc/self/task").list()).contains("" + tid[0]);
    boolean hidden = !Arrays.asList(new File("/proc").list()).contains("" + tid[0]);
    boolean stat = text(directory + "/stat").startsWith(tid[0] + " (" + second + ") ");
    t.setName("dehors");
    String third = text(directory + "/comm").trim();
    end.countDown();
    t.join();
    boolean gone = false;
    for (int i = 0; i < 100 && !gone; i++) {
      gone = !new File(directory).exists();
      if (!gone) Thread.sleep(20);
    }
    return first + ", " + second + ", " + third + ", listé " + listed + ", absent de /proc " + hidden + ", stat " + stat + ", fini " + gone;
  }

  static String maps() throws Exception {
    boolean ordered = true, clean = true, stack = false;
    long last = 0;
    List<String> all = lines("/proc/self/maps");
    for (String line : all) {
      String[] range = line.substring(0, line.indexOf(' ')).split("-");
      long from = Long.parseUnsignedLong(range[0], 16), to = Long.parseUnsignedLong(range[1], 16);
      ordered &= Long.compareUnsigned(from, last) >= 0 && Long.compareUnsigned(to, from) > 0;
      last = to;
      clean &= line.indexOf('\\') < 0 && !line.contains(":/") && !line.contains(".dll") && !line.contains(".exe");
      stack |= line.endsWith(" [stack]");
    }
    return "ordonné " + ordered + ", sans chemin de l'hôte " + clean + ", pile " + stack;
  }

  static String descriptors(File folder) throws Exception {
    File file = new File(folder, "proc-probe.txt");
    Files.write(file.toPath(), "contenu".getBytes(StandardCharsets.UTF_8));
    String result;
    try (FileInputStream in = new FileInputStream(file)) {
      in.read();
      String found = null;
      for (File link : new File("/proc/self/fd").listFiles()) {
        try {
          if (Os.readlink(link.getPath()).endsWith("/proc-probe.txt")) found = link.getName();
        } catch (ErrnoException e) {
          // closed since: the directory's own
        }
      }
      Map<String, String> info = values("/proc/self/fdinfo/" + found);
      boolean same = new File("/proc/self/fd/" + found).getCanonicalPath().equals(file.getCanonicalPath());
      file.delete();
      result = "position " + info.get("pos") + ", même fichier " + same + ", effacé "
          + Os.readlink("/proc/self/fd/" + found).endsWith("/proc-probe.txt (deleted)") + ", relu " + text("/proc/self/fd/" + found);
    }
    return result;
  }

  static String tables() throws IOException {
    boolean proc = false;
    for (String line : lines("/proc/self/mounts")) proc |= line.startsWith("proc /proc proc ");
    String open = "";
    for (String line : lines("/proc/self/limits")) if (line.startsWith("Max open files")) open = line.replaceAll(" +", " ").trim();
    boolean environment = false;
    for (String one : text("/proc/self/environ").split("\0")) environment |= one.equals("ANDROID_ROOT=" + System.getenv("ANDROID_ROOT"));
    return "mounts " + proc + ", " + open + ", environ " + environment;
  }

  public static void run(Object app) {
    PlatformProbe.check("processeurs", ProcProbe::processors);
    PlatformProbe.check("mémoire", ProcProbe::memory);
    PlatformProbe.check("processus", ProcProbe::process);
    PlatformProbe.check("liens", ProcProbe::links);
    PlatformProbe.check("fils", ProcProbe::threads);
    PlatformProbe.check("maps", ProcProbe::maps);
    PlatformProbe.check("descripteurs", () -> descriptors(new File("/data/data/com.anyandroid.samples.platform")));
    PlatformProbe.check("tables", ProcProbe::tables);
    for (String path : new String[] {"/proc/stat", "/proc/version", "/proc/uptime", "/proc/mounts", "/proc/net/tcp", "/proc/1", "/proc/1/cmdline",
                                     "/proc/self/net", "/sys", "/sys/class/net", "/proc/cpuinfo"}) {
      System.out.println("accès : " + refusal(path));
    }
  }
}
