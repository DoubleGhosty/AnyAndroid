// libnativeproc.so of the native-proc sample: /proc and /sys as libraries read them (the processors as the NDK's
// cpu_features counts them, a crash reporter's maps, threads and descriptors), built by clang and lld without the NDK.
// Each answer is compared with what the system says another way, and logged without a number of the machine's.
#include <stddef.h>
#include <stdint.h>

typedef struct FILE FILE;
typedef struct DIR DIR;
typedef long pthread_t;
struct dirent {
  uint64_t d_ino;
  int64_t d_off;
  uint16_t d_reclen;
  uint8_t d_type;
  char d_name[256];
};

extern int __android_log_print(int, const char*, const char*, ...);
extern int snprintf(char*, size_t, const char*, ...), sscanf(const char*, const char*, ...);
extern int strcmp(const char*, const char*), strncmp(const char*, const char*, size_t), memcmp(const void*, const void*, size_t);
extern char *strstr(const char*, const char*), *strchr(const char*, int);
extern size_t strlen(const char*), strcspn(const char*, const char*);
extern int atoi(const char*);
extern FILE* fopen(const char*, const char*);
extern char* fgets(char*, int, FILE*);
extern int fclose(FILE*);
extern DIR* opendir(const char*);
extern struct dirent* readdir(DIR*);
extern int closedir(DIR*), dirfd(DIR*);
extern int open(const char*, int, ...), openat(int, const char*, int, ...), close(int), access(const char*, int), stat(const char*, void*);
extern long read(int, void*, size_t), write(int, const void*, size_t), readlink(const char*, char*, size_t), sysconf(int);
extern int gettid(void), memfd_create(const char*, unsigned), ftruncate(int, long), munmap(void*, size_t);
extern void* mmap(void*, size_t, int, int, int, long);
extern unsigned long getauxval(unsigned long);
extern int pthread_create(pthread_t*, const void*, void* (*)(void*), void*), pthread_join(pthread_t, void**);
extern int pthread_setname_np(pthread_t, const char*);
extern pthread_t pthread_self(void);
extern int* __errno(void);

#define LOG(...) __android_log_print(4, "native-proc", __VA_ARGS__)
enum { kEnoent = 2, kEacces = 13 };
#ifdef __aarch64__
enum { kDirectory = 040000 };  // O_DIRECTORY
#else
enum { kDirectory = 0200000 };
#endif

static int good = 1;
static int must(int ok) {
  good &= ok;
  return ok;
}

// The whole file, with a NUL; its length, or -errno.
static long slurp(const char* path, char* out, size_t size) {
  const int fd = open(path, 0);
  if (fd < 0) return -*__errno();
  size_t n = 0;
  for (long got; n < size - 1 && (got = read(fd, out + n, size - 1 - n)) > 0;) n += (size_t)got;
  out[n] = 0;
  close(fd);
  return (long)n;
}

// cpu_features' cpulist_read_from: "0-3,8" as a set.
static void read_list(const char* path, uint8_t cpus[1024]) {
  char text[4096];
  if (slurp(path, text, sizeof text) <= 0) return;
  for (const char* p = text; *p >= '0' && *p <= '9';) {
    int first = atoi(p), last = first;
    while (*p >= '0' && *p <= '9') ++p;
    if (*p == '-') {
      last = atoi(++p);
      while (*p >= '0' && *p <= '9') ++p;
    }
    for (int i = first; i <= last && i < 1024; ++i) cpus[i]++;
    if (*p == ',') ++p;
  }
}

static void processors(int of_java) {
  uint8_t cpus[1024] = {0};
  read_list("/sys/devices/system/cpu/present", cpus);
  read_list("/sys/devices/system/cpu/possible", cpus);
  int listed = 0, described = 0, directories = 0, named = 0;
  for (int i = 0; i < 1024; ++i) listed += cpus[i] == 2;
  char line[8192];
  FILE* f = fopen("/proc/cpuinfo", "re");
  while (f && fgets(line, sizeof line, f)) {
    if (!strncmp(line, "processor\t: ", 12)) ++described;
#ifdef __aarch64__
    if (!strncmp(line, "Features\t: ", 11) && strstr(line, " asimd") && strstr(line, " aes")) ++named;
#else
    if (!strncmp(line, "flags\t\t: ", 9) && strstr(line, " sse2 ") && strstr(line, " lm ")) ++named;
#endif
  }
  if (f) fclose(f);
  DIR* d = opendir("/sys/devices/system/cpu");
  for (struct dirent* e; d && (e = readdir(d));) {
    if (!strncmp(e->d_name, "cpu", 3) && e->d_name[3] >= '0' && e->d_name[3] <= '9') ++directories;
  }
  if (d) closedir(d);
  const int online = (int)sysconf(97);  // _SC_NPROCESSORS_ONLN
  LOG("processeurs : cpu_features %d, cpuinfo %d, répertoires %d, Java %d, jeu d'instructions %d", must(listed == online),
      must(described == online), must(directories == online), must(of_java == online), must(named == online));
}

struct Named {
  int tid, same, in_task;
};
static void* named_thread(void* p) {
  struct Named* n = p;
  char path[64], text[64];
  pthread_setname_np(pthread_self(), "Fil natif");
  n->tid = gettid();
  snprintf(path, sizeof path, "/proc/self/task/%d/comm", n->tid);
  n->same = slurp(path, text, sizeof text) == 10 && !strcmp(text, "Fil natif\n");
  DIR* d = opendir("/proc/self/task");
  for (struct dirent* e; d && (e = readdir(d));) n->in_task |= atoi(e->d_name) == n->tid;
  if (d) closedir(d);
  return 0;
}

static void process(int tid_of_java) {
  char text[4096], path[96], target[512];
  const long size = slurp("/proc/self/cmdline", text, sizeof text);
  const int named = size > 0 && !strcmp(text, "com.anyandroid.samples.nativeproc");
  const int self = open("/proc/self", kDirectory);
  const int fd = openat(self, "comm", 0);
  const long n = read(fd, text, sizeof text - 1);
  text[n > 0 ? n : 0] = 0;
  close(fd);
  close(self);
  LOG("processus : cmdline %d, comm %s", must(named), text);
  long length = readlink("/proc/self/exe", target, sizeof target - 1);
  target[length > 0 ? length : 0] = 0;
  LOG("processus : exe %s, tid de Java %d", target, must(tid_of_java == gettid()));
  struct Named other = {0};
  pthread_t thread;
  if (!pthread_create(&thread, 0, named_thread, &other)) pthread_join(thread, 0);
  snprintf(path, sizeof path, "/proc/self/task/%d/comm", other.tid);
  const int gone = open(path, 0) < 0 && *__errno() == kEnoent;
  LOG("fil : nom %d, dans task %d, disparu %d", must(other.same), must(other.in_task), must(gone));
  // The auxiliary vector's AT_HWCAP is getauxval's.
  uint64_t aux[64] = {0};
  const int a = open("/proc/self/auxv", 0);
  const long bytes = read(a, aux, sizeof aux);
  close(a);
  int same = 0;
  for (long i = 0; i + 1 < bytes / 8; i += 2) same |= aux[i] == 16 && aux[i + 1] == getauxval(16);
  LOG("auxv : AT_HWCAP %d", must(same));
}

// The mapping that holds `address`: its rights and its name.
static int mapping(const void* address, char rights[5], char* name, size_t size, int* clean) {
  char line[1024];
  int found = 0;
  FILE* f = fopen("/proc/self/maps", "r");
  *clean = f != 0;
  while (f && fgets(line, sizeof line, f)) {
    unsigned long from = 0, to = 0;
    char r[8] = "";
    if (sscanf(line, "%lx-%lx %4s", &from, &to, r) != 3) *clean = 0;
    if (strchr(line, '\\') || strstr(line, ".dll") || strstr(line, ".exe") || strstr(line, ":/")) *clean = 0;
    if ((unsigned long)address < from || (unsigned long)address >= to) continue;
    found = 1;
    snprintf(rights, 5, "%s", r);
    line[strcspn(line, "\n")] = 0;
    snprintf(name, size, "%s", strlen(line) > 73 ? line + 73 : "");
  }
  if (f) fclose(f);
  return found;
}

static int data = 7;
static int zeros[4096];

static void memory(void) {
  static const char kLibrary[] = "/libnativeproc.so";
  char rights[3][5] = {"", "", ""}, name[3][512] = {"", "", ""};
  int clean = 0, local = 0;
  const int code = mapping((const void*)&memory, rights[0], name[0], sizeof name[0], &clean);
  const size_t n = strlen(name[0]);
  const int library = n > sizeof kLibrary && !strncmp(name[0], "/data/app/", 10) && !strcmp(name[0] + n - sizeof kLibrary + 1, kLibrary);
  LOG("maps : code %s %d, sans chemin de l'hôte %d", rights[0], must(code && library && !strcmp(rights[0], "r-xp")), must(clean));
  must(mapping(&data, rights[1], name[1], sizeof name[1], &clean) && mapping(&zeros[2048], rights[2], name[2], sizeof name[2], &clean));
  LOG("maps : données %s %d, zéros %s %s", rights[1], must(!strcmp(name[0], name[1])), rights[2], name[2]);
  must(mapping(&local, rights[1], name[1], sizeof name[1], &clean));
  LOG("maps : pile %s %s", rights[1], name[1]);
  // A memfd mapped, and opened again by its descriptor's link.
  const int fd = memfd_create("essai", 0);
  ftruncate(fd, 4096);
  char* shared = mmap(0, 4096, 3, 1, fd, 0);
  char link[64], target[128];
  snprintf(link, sizeof link, "/proc/self/fd/%d", fd);
  const long length = readlink(link, target, sizeof target - 1);
  target[length > 0 ? length : 0] = 0;
  must(mapping(shared, rights[2], name[2], sizeof name[2], &clean));
  LOG("memfd : lien %s, maps %s %s", target, rights[2], name[2]);
  const int again = open(link, 2);
  const int written = write(again, "ok", 2) == 2 && !memcmp(shared, "ok", 2);
  close(again);
  munmap(shared, 4096);
  LOG("memfd : rouvert %d, défait %d", must(written), must(!mapping(shared, rights[2], name[2], sizeof name[2], &clean) || !strstr(name[2], "essai")));
  close(fd);
  LOG("memfd : lien fermé %d", must(readlink(link, target, sizeof target) < 0 && *__errno() == kEnoent));
}

static void descriptors(void) {
  DIR* d = opendir("/proc/self/fd");
  int own = 0, resolved = 1;
  char path[64], target[512];
  for (struct dirent* e; d && (e = readdir(d));) {
    if (e->d_name[0] == '.') continue;
    own |= atoi(e->d_name) == dirfd(d);
    snprintf(path, sizeof path, "/proc/self/fd/%s", e->d_name);
    const long n = readlink(path, target, sizeof target - 1);
    target[n > 0 ? n : 0] = 0;
    if (n <= 0 || strchr(target, '\\') || (target[0] != '/' && !strchr(target, ':'))) resolved = 0;
  }
  if (d) closedir(d);
  LOG("descripteurs : le répertoire lui-même %d, tous nommés %d", must(own), must(resolved));
}

static int refused(int result) { return result < 0 ? *__errno() : 0; }
static void refusals(void) {
  uint64_t buffer[32];
  const int version = refused(access("/proc/version", 4)), stat_file = refused(open("/proc/stat", 0)), net = refused(open("/proc/net/tcp", 0));
  const int other = refused(stat("/proc/1", buffer)), sys = opendir("/sys") ? 0 : *__errno(), cpu = refused(stat("/proc/cpuinfo", buffer));
  must(version == kEacces && stat_file == kEacces && net == kEacces && other == kEnoent && sys == kEacces && !cpu);
  LOG("refus : version %d, stat %d, net/tcp %d, autre processus %d, /sys %d . cpuinfo %d", version, stat_file, net, other, sys, cpu);
}

__attribute__((visibility("default"))) uint8_t Java_com_anyandroid_samples_nativeproc_MainActivity_check(void* env, void* cls, int tid, int cpus) {
  (void)env;
  (void)cls;
  processors(cpus);
  process(tid);
  memory();
  descriptors();
  refusals();
  LOG("tout concorde : %d", good);
  return (uint8_t)good;
}
