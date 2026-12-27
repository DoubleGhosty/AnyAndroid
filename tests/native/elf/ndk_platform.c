// Small parts of libc (platform.cpp, core.cpp, process.cpp, net.cpp): mntent.h, utmp.h, nl_types.h, ftok, inotify,
// crash details, android_mallopt, the properties' list, malloc.h's walk of the blocks, several messages in a call,
// thread storage and its listeners, the stack protector's value. Expected results are bionic's
// (android-17.0.0_r1) and Linux's. Each function returns 0, or the line of the first check that failed.
#include <stddef.h>
#include <stdint.h>

#define CHECK(c) do { if (!(c)) return __LINE__; } while (0)
enum { EBADF = 9, EAGAIN = 11, EFAULT = 14, EINVAL = 22, ENOTSUP = 95 };
enum { O_WRONLY = 1, O_RDWR = 2, O_CREAT = 0100, O_TRUNC = 01000, O_NONBLOCK = 04000, O_CLOEXEC = 02000000 };

struct mntent { char *fsname, *dir, *type, *opts; int freq, passno; };
struct stat {
  uint64_t dev, ino;
  char rest[256];
};
struct event { int wd; uint32_t mask, cookie, len; char name[]; };
struct pollfd { int fd; short events, revents; };
struct epoll_event {
  uint32_t events;
  uint64_t data;
}
#ifdef __x86_64__
__attribute__((packed))
#endif
;
struct iovec { void* base; size_t len; };
struct msghdr { void* name; uint32_t namelen; struct iovec* iov; size_t iovlen; void* control; size_t controllen; int flags; };
struct mmsghdr { struct msghdr hdr; unsigned len; };
struct sockaddr_in { uint16_t family, port; uint32_t address; char zero[8]; };
struct crash_detail;
struct prop_info;

extern int* __errno(void);
#define errno (*__errno())
extern void *setmntent(const char*, const char*), *fopen(const char*, const char*);
extern struct mntent *getmntent(void*), *getmntent_r(void*, struct mntent*, char*, int);
extern int endmntent(void*), fclose(void*), utmpname(const char*), catclose(void*), ftok(const char*, int), stat(const char*, struct stat*);
extern char *hasmntopt(const struct mntent*, const char*), *catgets(void*, int, int, const char*);
extern void setutent(void), endutent(void), *getutent(void), *pututline(const void*), *catopen(const char*, int);
extern int inotify_init(void), inotify_init1(int), inotify_add_watch(int, const char*, uint32_t), inotify_rm_watch(int, int);
extern int open(const char*, int, ...), close(int), mkdir(const char*, unsigned), unlink(const char*), poll(struct pollfd*, unsigned long, int), fcntl(int, int, ...);
extern int epoll_create1(int), epoll_ctl(int, int, int, struct epoll_event*), epoll_wait(int, struct epoll_event*, int, int), usleep(unsigned);
extern long read(int, void*, size_t), write(int, const void*, size_t);
extern struct crash_detail* android_crash_detail_register(const void*, size_t, const void*, size_t);
extern void android_crash_detail_unregister(struct crash_detail*), android_crash_detail_replace_data(struct crash_detail*, const void*, size_t), android_crash_detail_replace_name(struct crash_detail*, const void*, size_t);
extern void android_set_abort_message(const char*), abort(void) __attribute__((noreturn));
extern _Bool android_mallopt(int, void*, size_t);
extern int mallopt(int, int), android_get_device_api_level(void), __system_properties_init(void);
extern int __system_property_foreach(void (*)(const struct prop_info*, void*), void*);
extern const struct prop_info *__system_property_find_nth(unsigned), *__system_property_find(const char*);
extern uint32_t __system_property_wait_any(uint32_t);
extern _Bool __system_property_wait(const struct prop_info*, uint32_t, uint32_t*, const long*);
extern void __system_property_read_callback(const struct prop_info*, void (*)(void*, const char*, const char*, uint32_t), void*);
extern void setprogname(const char*);
extern const char* getprogname(void);
extern void *malloc(size_t), free(void*), malloc_disable(void), malloc_enable(void);
extern int posix_memalign(void**, size_t, size_t), malloc_info(int, void*), malloc_iterate(uintptr_t, size_t, void (*)(uintptr_t, size_t, void*), void*);
extern long malloc_backtrace(void*, uintptr_t*, size_t);
extern int socket(int, int, int), bind(int, const void*, uint32_t), getsockname(int, void*, uint32_t*), connect(int, const void*, uint32_t), socketpair(int, int, int, int*);
extern int sendmmsg(int, const struct mmsghdr*, unsigned, int), recvmmsg(int, struct mmsghdr*, unsigned, int, const long*);
extern int pthread_create(void**, const void*, void* (*)(void*), void*), pthread_join(void*, void**), gettid(void);
extern int pthread_key_create(int*, void (*)(void*)), pthread_setspecific(int, const void*);
extern void __libc_get_static_tls_bounds(void**, void**), __libc_register_thread_exit_callback(void (*)(void));
extern void __libc_iterate_dynamic_tls(int, void (*)(void*, void*, size_t, void*), void*), __libc_register_dynamic_tls_listeners(void (*)(void*, void*), void (*)(void*, void*));
extern uintptr_t __stack_chk_guard;
extern void android_reset_stack_guards(void);
extern void *__malloc_hook, *__realloc_hook, *__free_hook, *__memalign_hook;
extern int strcmp(const char*, const char*), memcmp(const void*, const void*, size_t);
extern char* strstr(const char*, const char*);
extern size_t strlen(const char*);
extern void* memset(void*, int, size_t);

static int put(const char* path, const char* text) {
  const int fd = open(path, O_CREAT | O_WRONLY | O_TRUNC, 0600);
  return fd >= 0 && write(fd, text, strlen(text)) == (long)strlen(text) && close(fd) == 0;
}

int mount_tables(void) {
  CHECK(put("/data/mounts",
            "proc /proc proc rw,nosuid,hidepid=2 0 0\nnot a line\n\n  /dev/block/dm-5\t/data  f2fs lazytime,background_gc=on 1 2 # x\ntmpfs /dev tmpfs rw 0 -1"));
  void* f = setmntent("/data/mounts", "re");
  struct mntent* e = getmntent(f);
  CHECK(f && e && !strcmp(e->fsname, "proc") && !strcmp(e->dir, "/proc") && !strcmp(e->type, "proc") && !strcmp(e->opts, "rw,nosuid,hidepid=2") && !e->freq && !e->passno);
  CHECK(hasmntopt(e, "rw") == e->opts && hasmntopt(e, "nosuid") == e->opts + 3 && hasmntopt(e, "hidepid") == e->opts + 10 && !hasmntopt(e, "no") && !hasmntopt(e, "suid") && !hasmntopt(e, "hidepid=2x"));
  struct mntent mine;
  char line[128];
  CHECK(getmntent_r(f, &mine, line, sizeof line) == &mine && !strcmp(mine.fsname, "/dev/block/dm-5") && !strcmp(mine.dir, "/data") && !strcmp(mine.opts, "lazytime,background_gc=on") && mine.freq == 1 && mine.passno == 2);
  CHECK((e = getmntent(f)) && !strcmp(e->fsname, "tmpfs") && e->passno == -1 && !getmntent(f) && endmntent(f) == 1 && endmntent(NULL) == 1);
  CHECK(!setmntent("/data/none", "r"));
  return 0;
}
int nothing_kept(void) {
  setutent();
  errno = 0;
  CHECK(!getutent() && !pututline("") && utmpname("/data/utmp") == -1 && errno == ENOTSUP);
  endutent();
  CHECK(catopen("messages", 0) == (void*)-1 && !strcmp(catgets((void*)-1, 1, 1, "as given"), "as given"));
  errno = 0;
  CHECK(catclose((void*)-1) == -1 && errno == EBADF);
  CHECK(!__malloc_hook && !__realloc_hook && !__free_hook && !__memalign_hook);
  return 0;
}
int file_keys(void) {
  struct stat st;
  CHECK(put("/data/key", "k") && stat("/data/key", &st) == 0);
  CHECK((uint32_t)ftok("/data/key", 0x141) == (0x41u << 24 | (uint32_t)(st.dev & 0xff) << 16 | (uint32_t)(st.ino & 0xffff)));
  errno = 0;
  CHECK(ftok("/data/none", 1) == -1 && errno == 2);
  return 0;
}

static void* touch_later(void* path) {
  usleep(50000);
  return (void*)(long)put(path, "later");
}
int watched_files(void) {
  union { struct event event; char bytes[512]; } u;
  CHECK(mkdir("/data/watched", 0700) == 0);
  const int fd = inotify_init1(O_NONBLOCK | O_CLOEXEC);
  CHECK(fd > 2 && fcntl(fd, 1) == 1);  // FD_CLOEXEC
  errno = 0;
  CHECK(inotify_init1(1) == -1 && errno == EINVAL);
  errno = 0;
  CHECK(inotify_add_watch(fd, "/data/none", 0xfff) == -1 && errno == 2);
  errno = 0;
  CHECK(inotify_add_watch(fd, NULL, 0xfff) == -1 && errno == EFAULT);
  const int wd = inotify_add_watch(fd, "/data/watched", 0x100 | 0x200);  // IN_CREATE | IN_DELETE
  struct pollfd p = {fd, 1, 0};
  errno = 0;
  CHECK(wd == 1 && read(fd, &u, sizeof u) == -1 && errno == EAGAIN && poll(&p, 1, 0) == 0);
  CHECK(put("/data/watched/new", "x") && poll(&p, 1, 1000) == 1 && p.revents == 1);
  errno = 0;
  CHECK(read(fd, &u, 8) == -1 && errno == EINVAL);
  CHECK(read(fd, &u, sizeof u) == 32 && u.event.wd == wd && u.event.mask == 0x100 && u.event.len == 16 && !strcmp(u.event.name, "new"));
  CHECK(poll(&p, 1, 0) == 0 && unlink("/data/watched/new") == 0 && poll(&p, 1, 1000) == 1);
  // epoll sees it too.
  const int ep = epoll_create1(0);
  struct epoll_event want = {1, 42}, got = {0};
  CHECK(ep > 2 && epoll_ctl(ep, 1, fd, &want) == 0 && epoll_wait(ep, &got, 1, 1000) == 1 && got.data == 42 && got.events == 1);
  CHECK(read(fd, &u, sizeof u) == 32 && u.event.mask == 0x200 && epoll_wait(ep, &got, 1, 0) == 0 && close(ep) == 0);
  CHECK(inotify_rm_watch(fd, wd) == 0 && read(fd, &u, sizeof u) == 16 && u.event.mask == 0x8000);  // IN_IGNORED
  errno = 0;
  CHECK(inotify_rm_watch(fd, wd) == -1 && errno == EINVAL && close(fd) == 0);
  errno = 0;
  CHECK(inotify_add_watch(fd, "/data", 2) == -1 && errno == EBADF);
  // A read waits for another thread's change.
  const int waiting = inotify_init();
  void *thread, *wrote = NULL;
  CHECK(waiting > 2 && inotify_add_watch(waiting, "/data/watched", 0x100) == 1);
  CHECK(pthread_create(&thread, NULL, touch_later, "/data/watched/later") == 0);
  CHECK(read(waiting, &u, sizeof u) == 32 && !strcmp(u.event.name, "later") && pthread_join(thread, &wrote) == 0 && wrote && close(waiting) == 0);
  return 0;
}

int crash_details(void) {
  struct crash_detail* first = android_crash_detail_register("page", 4, "home", 4);
  struct crash_detail* second = android_crash_detail_register("gone", 4, "x", 1);
  CHECK(first && second && first != second);
  android_crash_detail_unregister(second);
  android_crash_detail_unregister(NULL);
  second = android_crash_detail_register("user", 4, "none", 4);
  android_crash_detail_replace_data(second, "anonymous!", 9);
  android_crash_detail_replace_name(first, "screen", 6);
  return 0;
}
void crash(void) {  // on a thread of its own
  android_set_abort_message("it stops here");
  abort();
}

int allocator_options(void) {
  _Bool on = 1;
  size_t limit = 1 << 20;
  CHECK(android_mallopt(9, &on, sizeof on) && !on);  // GET_PROCESS_PROFILEABLE
  CHECK(mallopt(-100, 1) == 1 && android_mallopt(12, &on, sizeof on) && on && mallopt(-100, 0) == 1 && android_mallopt(12, &on, sizeof on) && !on);
  CHECK(android_mallopt(4, NULL, 0));
  errno = 0;
  CHECK(!android_mallopt(4, &on, 1) && errno == EINVAL);
  errno = 0;
  CHECK(!android_mallopt(9, &on, 2) && errno == EINVAL);
  errno = 0;
  CHECK(!android_mallopt(3, &limit, sizeof limit) && errno == ENOTSUP);
  errno = 0;
  CHECK(!android_mallopt(99, NULL, 0) && errno == ENOTSUP);
  return 0;
}

static char g_names[256];
static void list(const struct prop_info* p, void* arg);
static void one(void* arg, const char* name, const char* value, uint32_t serial) {
  size_t n = strlen(g_names);
  (void)serial;
  ++*(int*)arg;
  for (; *name; ++name) g_names[n++] = *name;
  for (g_names[n++] = '='; *value; ++value) g_names[n++] = *value;
  g_names[n++] = ' ';
  g_names[n] = 0;
}
static void list(const struct prop_info* p, void* arg) { __system_property_read_callback(p, one, arg); }
int properties(void) {  // the test gives two
  int count = 0;
  uint32_t serial = 7;
  CHECK(__system_properties_init() == 0 && __system_property_foreach(list, &count) == 0 && count == 2);
  CHECK(!strcmp(g_names, "ro.aa.first=one ro.build.version.sdk=37 "));
  CHECK(__system_property_find_nth(0) == __system_property_find("ro.aa.first") && __system_property_find_nth(1) && !__system_property_find_nth(2));
  CHECK(__system_property_wait_any(5) == 0 && __system_property_wait(NULL, 5, &serial, NULL) && serial == 0);
  CHECK(!__system_property_wait(NULL, 0, &serial, (const long[]){0, 1000000}));
  CHECK(android_get_device_api_level() == 37);
  const char* before = getprogname();
  setprogname("/system/bin/mine");
  CHECK(!strcmp(getprogname(), "mine"));
  setprogname("alone");
  CHECK(!strcmp(getprogname(), "alone"));
  setprogname(before);
  return 0;
}

struct search { uintptr_t plain, aligned; size_t plain_size, aligned_size; int blocks; };
static void see(uintptr_t at, size_t size, void* arg) {
  struct search* s = arg;
  s->blocks++;
  if (at == s->plain) s->plain_size = size;
  if (at == s->aligned) s->aligned_size = size;
}
int heap_walk(void) {
  void *plain = malloc(12345), *aligned = NULL;
  CHECK(plain && posix_memalign(&aligned, 4096, 777) == 0);
  struct search s = {(uintptr_t)plain, (uintptr_t)aligned, 0, 0, 0}, narrow = s;
  malloc_disable();
  const int walked = malloc_iterate(0, SIZE_MAX, see, &s);
  malloc_enable();
  CHECK(walked == 0 && s.plain_size >= 12345 && s.plain_size < 12500 && s.aligned_size >= 777 && s.blocks > 2);
  CHECK(malloc_iterate((uintptr_t)plain, 1, see, &narrow) == 0 && narrow.blocks == 1 && narrow.plain_size == s.plain_size);
  uintptr_t frames[4];
  CHECK(malloc_backtrace(plain, frames, 4) == 0);
  void* f = fopen("/data/heap.xml", "we");
  CHECK(f && malloc_info(0, f) == 0 && fclose(f) == 0);
  static char text[1 << 16];
  const int fd = open("/data/heap.xml", 0);
  const long n = read(fd, text, sizeof text - 1);
  CHECK(n > 0 && close(fd) == 0 && !memcmp(text, "<malloc version=\"scudo-1\">\n<alloc size=\"", 40));
  free(plain);
  free(aligned);
  return 0;
}

int several_messages(void) {
  struct sockaddr_in a = {2, 0, 0x0100007f, {0}}, from[4];
  uint32_t size = sizeof a;
  const int in = socket(2, 2, 0), out = socket(2, 2, 0);
  CHECK(bind(in, &a, sizeof a) == 0 && getsockname(in, &a, &size) == 0);
  char texts[4][8];
  struct iovec sent[3] = {{"one", 3}, {"", 0}, {"three", 5}}, got[4];
  struct mmsghdr m[4];
  memset(m, 0, sizeof m);
  for (int i = 0; i < 3; ++i) m[i].hdr = (struct msghdr){&a, sizeof a, &sent[i], 1, NULL, 0, 0};
  CHECK(sendmmsg(out, m, 3, 0) == 3 && m[0].len == 3 && m[1].len == 0 && m[2].len == 5);
  usleep(20000);
  memset(m, 0, sizeof m);
  for (int i = 0; i < 4; ++i) got[i] = (struct iovec){texts[i], 8}, m[i].hdr = (struct msghdr){&from[i], sizeof from[i], &got[i], 1, NULL, 0, 0};
  CHECK(recvmmsg(in, m, 4, 0x10000, NULL) == 3);  // MSG_WAITFORONE
  CHECK(m[0].len == 3 && !memcmp(texts[0], "one", 3) && m[1].len == 0 && m[2].len == 5 && !memcmp(texts[2], "three", 5) && from[2].address == 0x0100007f && m[2].hdr.namelen == 16);
  errno = 0;
  CHECK(recvmmsg(in, m, 4, 0x40, NULL) == -1 && errno == EAGAIN);  // MSG_DONTWAIT
  errno = 0;
  CHECK(recvmmsg(in, m, 4, 0, (const long[]){0, 1000000000}) == -1 && errno == EINVAL);
  CHECK(recvmmsg(in, m, 0, 0, NULL) == 0 && close(in) == 0);
  errno = 0;
  CHECK(sendmmsg(in, m, 1, 0) == -1 && errno == EBADF && close(out) == 0);
  // Over a pair of local sockets: records keep their limits.
  int pair[2];
  CHECK(socketpair(1, 2, 0, pair) == 0);  // AF_UNIX, SOCK_DGRAM
  for (int i = 0; i < 3; ++i) m[i].hdr = (struct msghdr){NULL, 0, &sent[i ? 2 : 0], 1, NULL, 0, 0};
  CHECK(sendmmsg(pair[0], m, 2, 0) == 2);
  for (int i = 0; i < 3; ++i) m[i].hdr = (struct msghdr){NULL, 0, &got[i], 1, NULL, 0, 0};
  CHECK(recvmmsg(pair[1], m, 2, 0, NULL) == 2 && m[0].len == 3 && m[1].len == 5 && close(pair[0]) == 0 && close(pair[1]) == 0);
  return 0;
}

static __thread int g_own = 5;
static int g_exits[4], g_exit_count, g_key;
static void *g_made, *g_made_end, *g_destroyed;
static void exit_one(void) { g_exits[g_exit_count++ & 3] = 1; }
static void exit_two(void) { g_exits[g_exit_count++ & 3] = 2; }
static void key_gone(void* v) { g_exits[g_exit_count++ & 3] = (int)(long)v; }
static void block_made(void* begin, void* end) { g_made = begin, g_made_end = end; }
static void block_gone(void* begin, void* end) { (void)end, g_destroyed = begin; }
static void* use_storage(void* arg) {
  (void)arg;
  g_own = 9;
  pthread_setspecific(g_key, (void*)3);
  return &g_own;
}
struct blocks { int count, holds; size_t module; };
static void block(void* begin, void* end, size_t module, void* arg) {
  struct blocks* b = arg;
  b->count++;
  if ((char*)&g_own >= (char*)begin && (char*)&g_own < (char*)end) b->holds++, b->module = module;
}
int thread_storage(void) {
  void *begin = NULL, *end = NULL, *thread, *where = NULL;
  __libc_get_static_tls_bounds(&begin, &end);
#ifdef __aarch64__  // %fs has no address of its own on Windows
  CHECK(begin == __builtin_thread_pointer());
#endif
  CHECK(begin && end > begin && g_own == 5);
  struct blocks b = {0, 0, 0}, other = {0, 0, 0};
  __libc_iterate_dynamic_tls(gettid(), block, &b);
  CHECK(b.count >= 1 && b.holds == 1 && b.module >= 1);
  __libc_iterate_dynamic_tls(gettid() + 1, block, &other);
  CHECK(other.count == 0);
  __libc_register_dynamic_tls_listeners(block_made, block_gone);
  __libc_register_thread_exit_callback(exit_one);
  __libc_register_thread_exit_callback(exit_two);
  CHECK(pthread_key_create(&g_key, key_gone) == 0 && pthread_create(&thread, NULL, use_storage, NULL) == 0 && pthread_join(thread, &where) == 0);
  CHECK(where >= g_made && where < g_made_end && g_destroyed == g_made && g_own == 5);
  CHECK(g_exit_count == 3 && g_exits[0] == 3 && g_exits[1] == 2 && g_exits[2] == 1);  // the key's, then from the last
  __libc_register_dynamic_tls_listeners(NULL, NULL);
  return 0;
}
static uintptr_t own_guard(void) {
  uintptr_t v;
#ifdef __x86_64__
  __asm__ volatile("mov %%fs:40, %0" : "=r"(v));
#else
  v = ((uintptr_t*)__builtin_thread_pointer())[5];
#endif
  return v;
}
static void* other_guard(void* arg) {
  (void)arg;
  return (void*)own_guard();
}
int stack_guards(void) {
  const uintptr_t before = __stack_chk_guard;
  void *thread, *other = NULL;
  CHECK(before && own_guard() == before);
  android_reset_stack_guards();
  CHECK(__stack_chk_guard != before && own_guard() == __stack_chk_guard);
  CHECK(pthread_create(&thread, NULL, other_guard, NULL) == 0 && pthread_join(thread, &other) == 0 && (uintptr_t)other == __stack_chk_guard);
  return 0;
}

// The kernel's calls themselves: syscall(), then SVC #0 where the library's code can make one here. Their results
// are the kernel's: a negative errno, lengths and structures that libc's functions change.
#ifdef __aarch64__
#define N(x86_64, arm64) arm64
static long direct(long number, long a, long b, long c, long d, long e, long f) {
  register long x8 __asm__("x8") = number, x0 __asm__("x0") = a, x1 __asm__("x1") = b, x2 __asm__("x2") = c, x3 __asm__("x3") = d,
                x4 __asm__("x4") = e, x5 __asm__("x5") = f;
  __asm__ volatile("svc #0" : "+r"(x0) : "r"(x8), "r"(x1), "r"(x2), "r"(x3), "r"(x4), "r"(x5) : "memory");
  return x0;
}
#else
#define N(x86_64, arm64) x86_64
#endif
extern long syscall(long, ...);
extern int gettid(void), getpid(void);
extern void* memcpy(void*, const void*, size_t);
static long through_libc(long number, long a, long b, long c, long d, long e, long f) {
  errno = 0;
  const long r = syscall(number, a, b, c, d, e, f);
  return r == -1 && errno ? -(long)errno : r;
}
struct kernel_action { void* handler; unsigned long flags; void* restorer; unsigned long mask; };
static int g_got;
static void on_signal(int sig) { g_got = sig; }
static int kernel_calls(long (*call)(long, long, long, long, long, long, long)) {
#define SYS(n, ...) SYS_(n, __VA_ARGS__, 0, 0, 0, 0, 0, 0)
#define SYS_(n, a, b, c, d, e, f, ...) call(n, (long)(a), (long)(b), (long)(c), (long)(d), (long)(e), (long)(f))
  char text[64] = "";
  errno = 7;
  CHECK(SYS(N(39, 172), 0) == getpid() && SYS(N(186, 178), 0) == gettid() && SYS(N(218, 96), 0) == gettid());
  // Files, errors and lengths.
  int fd = (int)SYS(N(257, 56), -100, "/data/raw.txt", O_RDWR | O_CREAT | O_TRUNC | O_CLOEXEC, 0600);
  CHECK(fd >= 0 && SYS(N(1, 64), fd, "raw", 3) == 3 && SYS(N(8, 62), fd, -2, 2) == 1 && SYS(N(0, 63), fd, text, 9) == 2 && text[1] == 'w');
  CHECK(SYS(N(72, 25), fd, 1) == 1 && SYS(N(17, 67), fd, text, 2, 1) == 2 && text[0] == 'a');  // F_GETFD, pread64
  struct iovec parts[2] = {{text, 1}, {text + 8, 8}};
  CHECK(SYS(N(295, 69), fd, parts, 2, 0, 0) == 3 && text[0] == 'r' && text[9] == 'w');  // preadv
  struct stat by_number, by_name;
  memset(&by_number, 0, sizeof by_number), memset(&by_name, 0, sizeof by_name);
  CHECK(SYS(N(5, 80), fd, &by_number) == 0 && stat("/data/raw.txt", &by_name) == 0 && !memcmp(&by_number, &by_name, 64));
  CHECK(SYS(N(3, 57), fd) == 0 && SYS(N(3, 57), fd) == -EBADF && SYS(N(263, 35), -100, "/data/raw.txt", 0) == 0);
  CHECK(SYS(N(257, 56), -100, "/data/raw.txt", 0) == -2 && SYS(N(269, 48), -100, "/data", 0) == 0);  // ENOENT, faccessat
  CHECK(SYS(N(79, 17), text, sizeof text) == (long)strlen(text) + 1 && text[0] == '/' && SYS(N(79, 17), text, 1) == -34);  // getcwd
  // Memory.
  char* page = (char*)SYS(N(9, 222), 0, 4096, 3, 0x22, -1, 0);
  CHECK((uintptr_t)page < (uintptr_t)-4095 && ((uintptr_t)page & 4095) == 0);
  page[5] = 6;
  CHECK(SYS(N(11, 215), page, 4096) == 0 && SYS(N(9, 222), 0, 0, 3, 0x22, -1, 0) == -EINVAL);
  // Waits: epoll_event is packed on x86_64 only; a timespec and a mask with its size.
  int ends[2];
  const long now[2] = {0, 0};
  CHECK(SYS(N(293, 59), ends, O_NONBLOCK) == 0 && SYS(N(0, 63), ends[0], text, 1) == -EAGAIN);
  const int ep = (int)SYS(N(291, 20), 0);
  struct epoll_event want = {1, 0x1122334455667788}, seen[2];
  CHECK(ep >= 0 && SYS(N(233, 21), ep, 1, ends[0], &want) == 0 && SYS(N(281, 22), ep, seen, 2, 0, 0, 8) == 0);
  CHECK(SYS(N(1, 64), ends[1], "x", 1) == 1 && SYS(N(281, 22), ep, seen, 2, 1000, 0, 8) == 1 && seen[0].data == want.data);
  struct pollfd p = {ends[0], 1, 0};
  CHECK(SYS(N(271, 73), &p, 1, now, 0, 8) == 1 && p.revents == 1);
  CHECK(SYS(N(3, 57), ep) == 0 && SYS(N(3, 57), ends[0]) == 0 && SYS(N(3, 57), ends[1]) == 0);
  // Futexes and time.
  uint32_t word = 1;
  const long soon[2] = {0, 1000000}, never[2] = {0, 1000000000};
  CHECK(SYS(N(202, 98), &word, 128, 2, 0) == -EAGAIN && SYS(N(202, 98), &word, 128, 1, soon) == -110 && SYS(N(202, 98), &word, 129, 1) == 0);
  CHECK(SYS(N(202, 98), &word, 0, 1, never) == -EINVAL);
  long time[2] = {0, 0};
  CHECK(SYS(N(228, 113), 1, time) == 0 && time[0] + time[1] > 0 && SYS(N(230, 115), 1, 0, soon, 0) == 0 && SYS(N(230, 115), 1, 0, never, 0) == -EINVAL);
  // Scheduling: the size of the set, the nice value as the kernel gives it.
  uint64_t cpus[2] = {0, 0};
  unsigned cpu = 9999;
  CHECK(SYS(N(204, 123), 0, sizeof cpus, cpus) == 8 && cpus[0] && SYS(N(204, 123), 0, 7, cpus) == -EINVAL);
  CHECK(SYS(N(309, 168), &cpu, 0, 0) == 0 && cpu < 9999 && SYS(N(140, 141), 0, 0) == 20);
  // Signals: the kernel's struct sigaction and the size of its mask.
  struct kernel_action act = {(void*)on_signal, 0x10000000, 0, 0}, old, read;  // SA_RESTART
  CHECK(SYS(N(13, 134), 10, &act, &old, 8) == 0 && SYS(N(13, 134), 10, 0, &read, 8) == 0 && read.handler == (void*)on_signal && read.flags == act.flags);
  CHECK(SYS(N(13, 134), 10, &act, 0, 4) == -EINVAL && SYS(N(13, 134), 9, &act, 0, 8) == -EINVAL);
  g_got = 0;
  const uint64_t usr1 = 1 << 9;
  uint64_t waiting = 0;
  CHECK(SYS(N(14, 135), 0, &usr1, 0, 8) == 0 && SYS(N(234, 131), getpid(), gettid(), 10) == 0 && !g_got);
  CHECK(SYS(N(127, 136), &waiting, 8) == 0 && (waiting & usr1) && SYS(N(14, 135), 1, &usr1, 0, 8) == 0 && g_got == 10);
  CHECK(SYS(N(13, 134), 10, &old, 0, 8) == 0 && SYS(N(234, 131), getpid(), gettid(), 0) == 0);
  // What there is not.
  CHECK(SYS(N(219, 128), 0) == -38 && SYS(9999, 0) == -38);
  return 0;
}
int system_calls(void) {
  const int line = kernel_calls(through_libc);
  if (line) return line;
#ifdef __aarch64__
  errno = 7;
  const int again = kernel_calls(direct);
  if (again) return -again;
  CHECK(errno == 7);  // the kernel knows no errno
#endif
  return 0;
}

struct log_message {  // __android_log_message
  size_t size;
  int32_t buffer, priority;
  const char *tag, *file;
  uint32_t line;
  const char* message;
};
extern void __android_log_set_logger(void (*)(const struct log_message*)), __android_log_write_log_message(struct log_message*);
extern void __android_log_logd_logger(const struct log_message*), __android_log_stderr_logger(const struct log_message*);
extern void __android_log_logd_logger_with_timestamp(const struct log_message*, const long*);
extern void __android_log_set_default_tag(const char*), __android_log_set_aborter(void (*)(const char*)), __android_log_call_aborter(const char*);
extern int32_t __android_log_set_minimum_priority(int32_t), __android_log_get_minimum_priority(void);
extern int __android_log_write(int, const char*, const char*), __android_log_print(int, const char*, const char*, ...);
extern int __android_log_buf_write(int, int, const char*, const char*), __android_log_buf_print(int, int, const char*, const char*, ...);
extern int __android_log_is_loggable(int, const char*, int), __android_log_is_loggable_len(int, const char*, size_t, int);
extern void __android_log_assert(const char*, const char*, const char*, ...) __attribute__((noreturn));
enum { DEFAULT = 1, VERBOSE, DEBUG, INFO, WARN, ERROR, FATAL, SILENT };

static struct log_message g_line;
static char g_line_text[1200], g_line_tag[32], g_aborted[64];
static int g_lines;
static void copy(char* to, const char* from, size_t size) {
  size_t i = 0;
  for (; from[i] && i + 1 < size; ++i) to[i] = from[i];
  to[i] = 0;
}
static void keep_line(const struct log_message* m) {
  g_line = *m;
  copy(g_line_text, m->message, sizeof g_line_text);
  copy(g_line_tag, m->tag, sizeof g_line_tag);
  ++g_lines;
  errno = EBADF;  // not seen by the caller
}
static void keep_abort(const char* message) { copy(g_aborted, message, sizeof g_aborted); }

// The application's logger gets every line, whatever wrote it; the properties log.tag... (child_program.h) and the
// minimum priority decide which ones there are.
int log_lines(void) {
  char wide[1101];
  __android_log_set_logger(keep_line);
  g_lines = 0;
  errno = 0;
  CHECK(__android_log_print(INFO, "a", "%d-%s", 7, "x") == 1 && g_lines == 1 && g_line.size == sizeof g_line);
  CHECK(!strcmp(g_line_text, "7-x") && !strcmp(g_line_tag, "a") && g_line.priority == INFO && !g_line.buffer && !g_line.file && !g_line.line);
  CHECK(!errno);
  CHECK(__android_log_buf_write(4, ERROR, "b", "crash") == 1 && g_lines == 2 && g_line.buffer == 4 && !strcmp(g_line_text, "crash"));
  CHECK(__android_log_buf_print(2 /* events: not a text buffer */, ERROR, "b", "%d", 1) == 1 && g_lines == 2);
  memset(wide, 'w', 1100);
  wide[1100] = 0;
  CHECK(__android_log_print(INFO, "a", "%s", wide) == 1 && strlen(g_line_text) == 1023);  // LOG_BUF_SIZE
  CHECK(__android_log_write(INFO, "a", wide) == 1 && strlen(g_line_text) == 1100);
  __android_log_set_default_tag("by default");
  CHECK(__android_log_write(INFO, 0, "untagged") == 1 && !strcmp(g_line_tag, "by default"));
  // The properties: persist.log.tag.quiet=W, log.tag.quiet=V, log.tag.chatty=d, log.tag.none=false, log.tag.odd=x.
  g_lines = 0;
  CHECK(__android_log_write(INFO, "quiet", "no") == -1 && __android_log_write(WARN, "quiet", "yes") == 1 && g_lines == 1);
  CHECK(__android_log_is_loggable(DEBUG, "chatty", INFO) && !__android_log_is_loggable(VERBOSE, "chatty", VERBOSE));
  CHECK(!__android_log_is_loggable(FATAL, "none", VERBOSE) && __android_log_is_loggable(SILENT, "none", VERBOSE));
  CHECK(__android_log_is_loggable(INFO, "odd", INFO) && !__android_log_is_loggable(DEBUG, "odd", INFO));
  CHECK(!__android_log_is_loggable_len(INFO, "quiet-not", 5, VERBOSE) && __android_log_is_loggable_len(INFO, "quiet-not", 9, VERBOSE));
  // The minimum priority: the lower of it and the properties'; a message written directly is not filtered.
  CHECK(__android_log_get_minimum_priority() == DEFAULT && __android_log_set_minimum_priority(ERROR) == DEFAULT);
  CHECK(__android_log_write(WARN, "a", "no") == -1 && __android_log_write(ERROR, "a", "yes") == 1);
  CHECK(__android_log_write(WARN, "quiet", "yes") == 1 && __android_log_write(INFO, "quiet", "no") == -1);
  struct log_message m = {sizeof m, 0x7fffffff /* LOG_ID_DEFAULT */, DEBUG, 0, "here.c", 12, "direct"};
  g_lines = 0;
  __android_log_write_log_message(&m);
  CHECK(g_lines == 1 && !strcmp(g_line_tag, "by default") && !strcmp(g_line_text, "direct") && g_line.line == 12 && !strcmp(g_line.file, "here.c"));
  CHECK(__android_log_set_minimum_priority(DEFAULT) == ERROR);
  __android_log_set_aborter(keep_abort);
  __android_log_call_aborter("kept");
  CHECK(!strcmp(g_aborted, "kept"));
  // The platform's own loggers.
  const long when[2] = {1, 2};
  __android_log_set_logger(__android_log_stderr_logger);
  __android_log_write_log_message(&m);
  __android_log_set_logger(__android_log_logd_logger);
  CHECK(__android_log_write(INFO, "a", "to the log") == 1);
  __android_log_logd_logger_with_timestamp(&m, when);
  return 0;
}

// The assertion goes to the log, to the aborter, which returns here, then ends the process.
void failed_assertion(void) {
  __android_log_set_aborter(keep_abort);
  __android_log_assert("rate == 100%d", "a", 0);
}
