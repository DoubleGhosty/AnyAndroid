// Library loaded by the bionic tests (test_bionic.cpp): calls libc, libm, libdl and liblog as an
// NDK library does, with bionic's LP64 types (long and off_t are 64 bits, long double is
// binary128). Built without the NDK: the declarations below are bionic's (android-17.0.0_r1).
// Linked against empty libc.so, libm.so, libdl.so and liblog.so so that it names them in its
// DT_NEEDED, as an NDK library does; the loader satisfies them with the shims.
#include <stdarg.h>
#include <stddef.h>
#include <stdint.h>

typedef struct __sFILE FILE;
extern FILE* stdout;
extern int* __errno(void);
#define errno (*__errno())

extern void* malloc(size_t);
extern void* calloc(size_t, size_t);
extern void* realloc(void*, size_t);
extern void free(void*);
extern int posix_memalign(void**, size_t, size_t);
extern void* memalign(size_t, size_t);
extern size_t malloc_usable_size(const void*);

extern size_t strlen(const char*);
extern int strcmp(const char*, const char*);
extern char* strdup(const char*);
extern char* strerror(int);
extern void* memcpy(void*, const void*, size_t);
extern void* memset(void*, int, size_t);
extern long strtol(const char*, char**, int);
extern unsigned long strtoul(const char*, char**, int);
extern void qsort(void*, size_t, size_t, int (*)(const void*, const void*));
extern void* bsearch(const void*, const void*, size_t, size_t, int (*)(const void*, const void*));
extern int snprintf(char*, size_t, const char*, ...);
extern int vsnprintf(char*, size_t, const char*, va_list);
extern int asprintf(char**, const char*, ...);
extern char* getenv(const char*);
extern int setenv(const char*, const char*, int);
extern int toupper(int);
extern double sqrt(double);
extern double pow(double, double);
extern long lround(double);
extern float sinf(float);

#define O_RDONLY 0
#define O_WRONLY 01
#define O_RDWR 02
#define O_CREAT 0100
#define O_TRUNC 01000
#define SEEK_SET 0
#define SEEK_END 2
struct timespec {
  long tv_sec;
  long tv_nsec;
};
struct stat {  // x86_64 (__STAT64_BODY)
  unsigned long st_dev, st_ino, st_nlink;
  unsigned int st_mode, st_uid, st_gid, __pad0;
  unsigned long st_rdev;
  long st_size, st_blksize, st_blocks;
  struct timespec st_atim, st_mtim, st_ctim;
  long __pad3[3];
};
#define F_GETLK 5
#define F_SETLK 6
#define F_RDLCK 0
#define F_WRLCK 1
#define F_UNLCK 2
struct flock {  // x86_64
  short l_type, l_whence;
  long l_start, l_len;
  int l_pid;
};
extern int fcntl(int, int, ...);
#define PROP_VALUE_MAX 92
typedef struct prop_info prop_info;
extern int __system_property_get(const char*, char*);
extern const prop_info* __system_property_find(const char*);
extern void __system_property_read_callback(const prop_info*,
                                            void (*)(void*, const char*, const char*, uint32_t), void*);
extern int open(const char*, int, ...);
extern long read(int, void*, size_t);
extern long write(int, const void*, size_t);
extern long lseek(int, long, int);
extern int close(int);
extern int fstat(int, struct stat*);
extern int stat(const char*, struct stat*);
extern int unlink(const char*);
extern int mkdir(const char*, unsigned);
extern FILE* fopen(const char*, const char*);
extern int fprintf(FILE*, const char*, ...);
extern char* fgets(char*, int, FILE*);
extern int fclose(FILE*);
extern long ftell(FILE*);
extern int fseek(FILE*, long, int);

typedef struct {
  int32_t __private[10];
} pthread_mutex_t;
typedef struct {
  int32_t __private[12];
} pthread_cond_t;
typedef long pthread_mutexattr_t;
typedef int pthread_once_t;
typedef int pthread_key_t;
#define PTHREAD_MUTEX_INITIALIZER { { ((0 & 3) << 14) } }
#define PTHREAD_RECURSIVE_MUTEX_INITIALIZER_NP { { ((1 & 3) << 14) } }
#define PTHREAD_ERRORCHECK_MUTEX_INITIALIZER_NP { { ((2 & 3) << 14) } }
extern int pthread_mutex_lock(pthread_mutex_t*);
extern int pthread_mutex_trylock(pthread_mutex_t*);
extern int pthread_mutex_unlock(pthread_mutex_t*);
extern int pthread_cond_wait(pthread_cond_t*, pthread_mutex_t*);
extern int pthread_cond_broadcast(pthread_cond_t*);
extern int pthread_once(pthread_once_t*, void (*)(void));
extern int pthread_key_create(pthread_key_t*, void (*)(void*));
extern int pthread_setspecific(pthread_key_t, const void*);
extern void* pthread_getspecific(pthread_key_t);
extern int clock_gettime(int, struct timespec*);
extern long time(long*);

extern void* dlopen(const char*, int);
extern void* dlsym(void*, const char*);
extern char* dlerror(void);
extern int dlclose(void*);
#define RTLD_NOW 2
#define RTLD_DEFAULT ((void*)0)

extern int __android_log_print(int, const char*, const char*, ...);
extern int __android_log_write(int, const char*, const char*);
extern int __cxa_atexit(void (*)(void*), void*, void*);

// --- formatting ---------------------------------------------------------------------------------

int format_numbers(char* out, size_t size) {
  return snprintf(out, size, "%d|%ld|%lld|%u|%x|%5.2f|%e|%g|%%|%c|%-4s|%.3s|%s|%p|%p|%zu|%hhd|%08.3f",
                  -7, 9000000000L, -9000000001LL, 4000000000u, 255u, 3.14159, 12345.678, 0.0001, 'z', "ab",
                  "abcdef", (char*)0, (void*)0x1234, (void*)0, (size_t)42, 300, -2.5);
}

int format_long_double(char* out, size_t size) {
  long double v = 1.5L;
  long double big = -1e300L;
  return snprintf(out, size, "%Lf %.1Le %d", v, big, 7);
}

// Many arguments: past the six integer and eight floating registers, they are read from the stack.
int format_many(char* out, size_t size) {
  return snprintf(out, size, "%d %d %d %d %d %d %d %d %.1f %.1f %.1f %.1f %.1f %.1f %.1f %.1f %.1f %.1f",
                  1, 2, 3, 4, 5, 6, 7, 8, 1.0, 2.0, 3.0, 4.0, 5.0, 6.0, 7.0, 8.0, 9.0, 10.0);
}

static int forward(char* out, size_t size, const char* fmt, ...) {
  va_list ap;
  va_start(ap, fmt);
  int n = vsnprintf(out, size, fmt, ap);
  va_end(ap);
  return n;
}
int format_va_list(char* out, size_t size) { return forward(out, size, "%s-%d-%.2f", "va", 42, 0.5); }

int format_truncated(char* out) { return snprintf(out, 6, "%s", "abcdefghij"); }

int format_errno(char* out, size_t size) {
  errno = 2;
  return snprintf(out, size, "%m");
}

int format_asprintf(char* out, size_t size) {
  char* p = 0;
  int n = asprintf(&p, "%s=%d", "x", 12);
  snprintf(out, size, "%s", p);
  free(p);
  return n;
}

int format_n(void) {  // FORTIFY refuses %n
  int count = 0;
  char buf[8];
  return snprintf(buf, sizeof(buf), "ab%n", &count);
}

// --- memory and strings -------------------------------------------------------------------------

int memory(void) {
  char* p = malloc(10);
  if (!p) return 1;
  memcpy(p, "123456789", 10);
  p = realloc(p, 100000);
  if (!p || strcmp(p, "123456789") != 0) return 2;
  free(p);
  int* z = calloc(100, sizeof(int));
  for (int i = 0; i < 100; ++i) {
    if (z[i]) return 3;
  }
  free(z);
  void* a = 0;
  if (posix_memalign(&a, 256, 1000) != 0 || ((uintptr_t)a & 255)) return 4;
  if (malloc_usable_size(a) < 1000) return 5;
  a = realloc(a, 5000);  // an aligned block may be reallocated and freed like any other
  free(a);
  void* b = memalign(4096, 10);
  if (!b || ((uintptr_t)b & 4095)) return 6;
  free(b);
  if (posix_memalign(&a, 3, 8) != 22) return 7;  // EINVAL, errno untouched
  return 0;
}

static int compare_ints(const void* a, const void* b) { return *(const int*)a - *(const int*)b; }

long strings(void) {
  char* d = strdup("android");
  if (strlen(d) != 7 || strcmp(d, "android") != 0) return 1;
  free(d);
  if (strtol("9000000000", 0, 10) != 9000000000L) return 2;  // long is 64 bits
  if (strtoul("ffffffffff", 0, 16) != 0xffffffffffUL) return 3;
  errno = 0;
  if (strtol("99999999999999999999", 0, 10) != 0x7fffffffffffffffL || errno != 34) return 4;  // ERANGE
  int v[] = {5, 3, 9, 1, 7, 2, 8};
  qsort(v, 7, sizeof(int), compare_ints);
  for (int i = 1; i < 7; ++i) {
    if (v[i - 1] > v[i]) return 5;
  }
  int key = 7;
  int* found = bsearch(&key, v, 7, sizeof(int), compare_ints);
  if (!found || *found != 7) return 6;
  if (strcmp(strerror(2), "No such file or directory") != 0) return 7;
  if (strcmp(strerror(1234), "Unknown error 1234") != 0) return 8;
  if (toupper('q') != 'Q' || toupper(0xe9) != 0xe9) return 9;
  if (setenv("AA_TEST", "1", 1) != 0 || strcmp(getenv("AA_TEST"), "1") != 0) return 10;
  if (getenv("AA_ABSENT")) return 11;
  return 0;
}

long math(void) {
  if (sqrt(2.25) != 1.5 || pow(2.0, 10.0) != 1024.0) return 1;
  if (lround(2.5) != 3 || lround(-1e12) != -1000000000000L) return 2;
  if (sinf(0.0f) != 0.0f) return 3;
  return 0;
}

// --- files --------------------------------------------------------------------------------------

int files(const char* dir) {
  char path[256];
  snprintf(path, sizeof(path), "%s/sub", dir);
  if (mkdir(path, 0700) != 0) return 1;
  snprintf(path, sizeof(path), "%s/sub/file.txt", dir);
  int fd = open(path, O_CREAT | O_TRUNC | O_RDWR, 0600);
  if (fd < 3) return 2;
  if (write(fd, "hello bionic", 12) != 12) return 3;
  if (lseek(fd, 6, SEEK_SET) != 6) return 4;
  char buf[16] = {0};
  if (read(fd, buf, sizeof(buf)) != 6 || strcmp(buf, "bionic") != 0) return 5;
  struct stat st;
  if (fstat(fd, &st) != 0 || st.st_size != 12 || (st.st_mode & 0170000) != 0100000) return 6;
  if (close(fd) != 0) return 7;
  if (stat(path, &st) != 0 || st.st_size != 12) return 8;

  FILE* f = fopen(path, "a+");
  if (!f) return 9;
  if (fprintf(f, "\nline %d\n", 2) != 8) return 10;
  if (fseek(f, 0, SEEK_SET) != 0) return 11;
  char line[64];
  if (!fgets(line, sizeof(line), f) || strcmp(line, "hello bionic\n") != 0) return 12;
  if (!fgets(line, sizeof(line), f) || strcmp(line, "line 2\n") != 0) return 13;
  if (fgets(line, sizeof(line), f)) return 14;  // end of file
  if (fseek(f, 0, SEEK_END) != 0 || ftell(f) != 20) return 15;
  if (fclose(f) != 0) return 16;

  // Record locks (LevelDB's LOCK file): granted in the one process, none found by F_GETLK.
  fd = open(path, O_RDWR);
  if (fd < 3) return 20;
  struct flock lock = {.l_type = F_WRLCK, .l_whence = SEEK_SET};
  if (fcntl(fd, F_SETLK, &lock) != 0) return 21;
  struct flock probe = {.l_type = F_WRLCK, .l_whence = SEEK_SET};
  if (fcntl(fd, F_GETLK, &probe) != 0 || probe.l_type != F_UNLCK) return 22;
  lock.l_type = F_UNLCK;
  if (fcntl(fd, F_SETLK, &lock) != 0 || close(fd) != 0) return 23;

  if (unlink(path) != 0) return 17;
  errno = 0;
  if (open(path, O_RDONLY) != -1 || errno != 2) return 18;  // ENOENT, Linux's value
  errno = 0;
  if (close(12345) != -1 || errno != 9) return 19;  // EBADF
  return 0;
}

// The system properties of the process (__system_property_get, _find, _read_callback).
static void property_seen(void* cookie, const char* name, const char* value, uint32_t serial) {
  (void)serial;
  snprintf((char*)cookie, 128, "%s=%s", name, value);
}

int properties(void) {
  char value[PROP_VALUE_MAX];
  if (__system_property_get("ro.aa.test", value) != 3 || strcmp(value, "oui") != 0) return 1;
  if (__system_property_get("ro.aa.absent", value) != 0 || value[0] != 0) return 2;
  if (__system_property_find("ro.aa.absent") != NULL) return 3;
  const prop_info* pi = __system_property_find("ro.aa.test");
  if (!pi || __system_property_find("ro.aa.test") != pi) return 4;
  char seen[128] = {0};
  __system_property_read_callback(pi, property_seen, seen);
  if (strcmp(seen, "ro.aa.test=oui") != 0) return 5;
  return 0;
}

// A descriptor the host opened (the libcore, in a process) is usable here.
long read_descriptor(int fd, char* out, size_t size) { return read(fd, out, size); }

// --- threads ------------------------------------------------------------------------------------

static pthread_mutex_t recursive = PTHREAD_RECURSIVE_MUTEX_INITIALIZER_NP;
static pthread_mutex_t checked = PTHREAD_ERRORCHECK_MUTEX_INITIALIZER_NP;
static pthread_once_t once = 0;
static int once_count;
static void once_routine(void) { ++once_count; }

int mutexes(void) {
  if (pthread_mutex_lock(&recursive) || pthread_mutex_lock(&recursive)) return 1;
  if (pthread_mutex_unlock(&recursive) || pthread_mutex_unlock(&recursive)) return 2;
  if (pthread_mutex_unlock(&recursive) != 1) return 3;  // EPERM: not locked
  if (pthread_mutex_lock(&checked)) return 4;
  if (pthread_mutex_lock(&checked) != 35) return 5;  // EDEADLK
  if (pthread_mutex_unlock(&checked)) return 6;
  pthread_once(&once, once_routine);
  pthread_once(&once, once_routine);
  if (once_count != 1) return 7;
  pthread_key_t key;
  if (pthread_key_create(&key, 0) != 0 || pthread_getspecific(key) != 0) return 8;
  int value;
  if (pthread_setspecific(key, &value) != 0 || pthread_getspecific(key) != &value) return 9;
  return 0;
}

// A flag guarded by a mutex and a condition variable: one thread waits, another sets it.
static pthread_mutex_t lock = PTHREAD_MUTEX_INITIALIZER;
static pthread_cond_t cond;  // PTHREAD_COND_INITIALIZER: zeros
static int flag;

int wait_flag(void) {
  pthread_mutex_lock(&lock);
  while (!flag) pthread_cond_wait(&cond, &lock);
  int v = flag;
  pthread_mutex_unlock(&lock);
  return v;
}

int try_lock(void) {
  int r = pthread_mutex_trylock(&lock);
  if (r == 0) pthread_mutex_unlock(&lock);
  return r;
}

void set_flag(int v) {
  pthread_mutex_lock(&lock);
  flag = v;
  pthread_cond_broadcast(&cond);
  pthread_mutex_unlock(&lock);
}

long monotonic_millis(void) {
  struct timespec ts;
  if (clock_gettime(1 /* CLOCK_MONOTONIC */, &ts) != 0) return -1;
  return ts.tv_sec * 1000 + ts.tv_nsec / 1000000;
}

long wall_seconds(void) { return time(0); }

// --- libdl, liblog, exit handlers ---------------------------------------------------------------

int dynamic(char* error, size_t size) {
  void* dep = dlopen("libaa_elfdep.so", RTLD_NOW);
  if (!dep) return 1;
  int (*value)(void) = (int (*)(void))dlsym(dep, "dep_value");
  if (!value || value() != 7) return 2;
  if (dlsym(RTLD_DEFAULT, "strlen") == 0) return 3;
  void* libc = dlopen("libc.so", RTLD_NOW);
  if (!libc || dlsym(libc, "malloc") == 0) return 4;
  if (dlsym(dep, "nowhere")) return 5;
  if (strcmp(dlerror(), "undefined symbol: nowhere") != 0) return 6;
  if (dlerror()) return 7;  // reported once
  if (dlopen("libnope.so", RTLD_NOW)) return 8;
  snprintf(error, size, "%s", dlerror());
  if (dlopen("libaa_elfdep.so", 0x40000)) return 9;  // invalid flags
  return dlclose(dep);
}

int log_messages(void) {
  int r = __android_log_print(4, "bionic-test", "value=%d %s", 42, "ok");
  if (r != 1) return 1;
  if (__android_log_write(6, "bionic-test", "plain") != 1) return 2;
  if (__android_log_write(1, "bionic-test", "default") != -1) return 3;  // below VERBOSE: -EPERM
  return 0;
}

static int finalized;
static void on_exit_handler(void* arg) { finalized = *(int*)arg; }
static int exit_value = 5;
static char dso_marker;  // stands for the __dso_handle crtbegin_so would define
void* dso(void) { return &dso_marker; }
int register_exit(void) { return __cxa_atexit(on_exit_handler, &exit_value, &dso_marker); }
int finalized_value(void) { return finalized; }
