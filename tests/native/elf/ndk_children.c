// The child processes of native code (children.cpp, test_bionic.cpp, test_arm64.cpp): posix_spawn with its
// attributes and file actions, wait and its kin, SIGCHLD, pidfd_open. The test gives two programs: /data/copy
// writes its input to its output and ends with 5, /data/stay waits to be ended. Expected results are bionic's
// (android-17.0.0_r1) and Linux's. Each function returns 0, or the line of the first check that failed.
#include <stddef.h>
#include <stdint.h>

#define CHECK(c) do { if (!(c)) return __LINE__; } while (0)
enum { EPERM = 1, ENOENT = 2, ESRCH = 3, EINTR = 4, EBADF = 9, ECHILD = 10, EINVAL = 22 };
enum { SIGKILL = 9, SIGUSR1 = 10, SIGTERM = 15, SIGCHLD = 17, SIGCONT = 18 };
enum { WNOHANG = 1, WEXITED = 4, WNOWAIT = 0x1000000, P_ALL = 0, P_PID = 1, P_PGID = 2, P_PIDFD = 3 };

struct action;
struct attr;
struct siginfo { int signo, error, code, pad, pid; unsigned uid; int status; char rest[100]; };
struct sigaction { int flags; void (*handler)(int, struct siginfo*, void*); unsigned long mask; void (*restorer)(void); };
struct pollfd { int fd; short events, revents; };
struct rusage { long user[2], system[2], max_rss, rest[13]; };
struct itimerval { long interval[2], value[2]; };

extern int* __errno(void);
#define errno (*__errno())
extern char** environ;
extern int posix_spawn(int*, const char*, struct action* const*, struct attr* const*, char* const*, char* const*);
extern int posix_spawnp(int*, const char*, struct action* const*, struct attr* const*, char* const*, char* const*);
extern int posix_spawnattr_init(struct attr**), posix_spawnattr_destroy(struct attr**), posix_spawnattr_setflags(struct attr**, short), posix_spawnattr_getflags(struct attr* const*, short*);
extern int posix_spawnattr_setpgroup(struct attr**, int), posix_spawnattr_getpgroup(struct attr* const*, int*), posix_spawnattr_setsigmask(struct attr**, const unsigned long*), posix_spawnattr_getsigmask64(struct attr* const*, unsigned long*);
extern int posix_spawnattr_setsigdefault(struct attr**, const unsigned long*), posix_spawnattr_getsigdefault(struct attr* const*, unsigned long*), posix_spawnattr_setschedpolicy(struct attr**, int), posix_spawnattr_getschedpolicy(struct attr* const*, int*);
extern int posix_spawnattr_setschedparam(struct attr**, const int*), posix_spawnattr_getschedparam(struct attr* const*, int*);
extern int posix_spawn_file_actions_init(struct action**), posix_spawn_file_actions_destroy(struct action**), posix_spawn_file_actions_addopen(struct action**, int, const char*, int, unsigned);
extern int posix_spawn_file_actions_addclose(struct action**, int), posix_spawn_file_actions_adddup2(struct action**, int, int), posix_spawn_file_actions_addchdir_np(struct action**, const char*), posix_spawn_file_actions_addfchdir_np(struct action**, int);
extern int wait(int*), waitpid(int, int*, int), wait4(int, int*, int, struct rusage*), waitid(int, unsigned, struct siginfo*, int), kill(int, int), getpid(void);
extern int pidfd_open(int, unsigned), pidfd_getfd(int, int, unsigned), pidfd_send_signal(int, int, struct siginfo*, unsigned), poll(struct pollfd*, unsigned long, int);
extern int sigaction(int, const struct sigaction*, struct sigaction*), setitimer(int, const struct itimerval*, struct itimerval*), usleep(unsigned), system(const char*);
extern int pipe(int*), open(const char*, int, ...), close(int), fcntl(int, int, ...), chdir(const char*), mkdir(const char*, unsigned);
extern long read(int, void*, size_t), write(int, const void*, size_t);
extern int execl(const char*, const char*, ...), execlp(const char*, const char*, ...), execle(const char*, const char*, ...), fexecve(int, char* const*, char* const*);
extern long process_madvise(int, const void*, unsigned long, int, unsigned);
extern unsigned getuid(void);
extern char* getcwd(char*, size_t);
extern int strcmp(const char*, const char*), memcmp(const void*, const void*, size_t);
extern size_t strlen(const char*);

static char* const kCopy[] = {"copy", "one two", NULL};
static volatile int g_ended;
static struct siginfo g_info;
static void ended(int sig, struct siginfo* info, void* context) {
  (void)sig, (void)context;
  g_info = *info;
  g_ended = g_ended + 1;
}

int spawn_attributes(void) {
  struct attr* a;
  short flags = 7;
  int number = 7;
  unsigned long set = 0x123456789, got = 0;
  CHECK(posix_spawnattr_init(&a) == 0 && posix_spawnattr_getflags(&a, &flags) == 0 && flags == 0);
  CHECK(posix_spawnattr_setflags(&a, 0x1ff) == 0 && posix_spawnattr_getflags(&a, &flags) == 0 && flags == 0x1ff);
  CHECK(posix_spawnattr_setflags(&a, 0x200) == EINVAL);
  CHECK(posix_spawnattr_getpgroup(&a, &number) == 0 && number == 0 && posix_spawnattr_setpgroup(&a, 12) == 0 && posix_spawnattr_getpgroup(&a, &number) == 0 && number == 12);
  CHECK(posix_spawnattr_setsigmask(&a, &set) == 0 && posix_spawnattr_getsigmask64(&a, &got) == 0 && got == set);
  CHECK(posix_spawnattr_getsigdefault(&a, &got) == 0 && got == 0 && posix_spawnattr_setsigdefault(&a, &set) == 0 && posix_spawnattr_getsigdefault(&a, &got) == 0 && got == set);
  CHECK(posix_spawnattr_setschedpolicy(&a, 3) == 0 && posix_spawnattr_getschedpolicy(&a, &number) == 0 && number == 3);
  CHECK(posix_spawnattr_setschedparam(&a, &(int){9}) == 0 && posix_spawnattr_getschedparam(&a, &number) == 0 && number == 9);
  CHECK(posix_spawnattr_destroy(&a) == 0 && a == NULL);
  struct action* actions;
  CHECK(posix_spawn_file_actions_init(&actions) == 0 && posix_spawn_file_actions_addclose(&actions, -1) == EBADF);
  CHECK(posix_spawn_file_actions_adddup2(&actions, 1, -1) == EBADF && posix_spawn_file_actions_addopen(&actions, -1, "/x", 0, 0) == EBADF);
  CHECK(posix_spawn_file_actions_addfchdir_np(&actions, -1) == EBADF && posix_spawn_file_actions_destroy(&actions) == 0 && actions == NULL);
  return 0;
}

// Text through a child, by two pipes, its end by waitpid.
int through_a_child(void) {
  struct action* actions;
  int in[2], out[2], pid = 0, status = 0;
  char text[64];
  CHECK(pipe(in) == 0 && pipe(out) == 0 && posix_spawn_file_actions_init(&actions) == 0);
  CHECK(posix_spawn_file_actions_adddup2(&actions, in[0], 0) == 0 && posix_spawn_file_actions_adddup2(&actions, out[1], 1) == 0);
  CHECK(posix_spawn_file_actions_addclose(&actions, in[1]) == 0);
  CHECK(posix_spawn(&pid, "/data/copy", &actions, NULL, kCopy, environ) == 0 && pid > 0);
  CHECK(posix_spawn_file_actions_destroy(&actions) == 0 && close(in[0]) == 0 && close(out[1]) == 0);
  CHECK(waitpid(pid, &status, WNOHANG) == 0 && write(in[1], "hello\nworld\n", 12) == 12 && close(in[1]) == 0);
  size_t have = 0;
  for (long n; (n = read(out[0], text + have, sizeof text - have)) > 0; have += (size_t)n) {
  }
  CHECK(have == 12 && memcmp(text, "hello\nworld\n", 12) == 0 && close(out[0]) == 0);
  CHECK(waitpid(pid, &status, 0) == pid && status == 5 << 8);
  errno = 0;
  CHECK(waitpid(pid, &status, 0) == -1 && errno == ECHILD);
  errno = 0;
  CHECK(kill(pid, 0) == -1 && errno == ESRCH);
  return 0;
}

// Files opened by the actions, from the directory they set; the caller's stays.
int files_of_a_child(void) {
  struct action* actions;
  char text[32], cwd[32];
  int pid, status = 0, fd = open("/data/in.txt", 01101, 0600);
  CHECK(fd >= 0 && write(fd, "from a file\n", 12) == 12 && close(fd) == 0 && mkdir("/data/there", 0700) == 0 && chdir("/data") == 0);
  CHECK(posix_spawn_file_actions_init(&actions) == 0 && posix_spawn_file_actions_addopen(&actions, 0, "in.txt", 0, 0) == 0);
  CHECK(posix_spawn_file_actions_addchdir_np(&actions, "there") == 0 && posix_spawn_file_actions_addopen(&actions, 1, "out.txt", 01101, 0600) == 0);
  CHECK(posix_spawn(&pid, "../copy", &actions, NULL, kCopy, NULL) == 0 && wait(&status) == pid && status == 5 << 8);
  CHECK(posix_spawn_file_actions_destroy(&actions) == 0 && strcmp(getcwd(cwd, sizeof cwd), "/data") == 0);
  fd = open("/data/there/out.txt", 0);
  CHECK(fd >= 0 && read(fd, text, sizeof text) == 12 && memcmp(text, "from a file\n", 12) == 0 && close(fd) == 0);
  // Added at the end of a file, whose descriptor is moved with it.
  fd = open("/data/there/out.txt", 02);
  CHECK(fd >= 0 && write(fd, "ab", 2) == 2 && posix_spawn_file_actions_init(&actions) == 0);
  CHECK(posix_spawn_file_actions_addopen(&actions, 0, "/data/in.txt", 0, 0) == 0 && posix_spawn_file_actions_adddup2(&actions, fd, 1) == 0);
  CHECK(posix_spawn(&pid, "/data/copy", &actions, NULL, kCopy, NULL) == 0 && waitpid(pid, &status, 0) == pid && write(fd, "c", 1) == 1 && close(fd) == 0);
  fd = open("/data/there/out.txt", 0);
  CHECK(fd >= 0 && read(fd, text, sizeof text) == 15 && memcmp(text, "abfrom a file\nc", 15) == 0 && close(fd) == 0);
  CHECK(posix_spawn_file_actions_destroy(&actions) == 0 && chdir("/data") == 0);
  return 0;
}

static int spawn_status(const char* name, struct action* const* actions, struct attr* const* attr) {
  int pid = 0, status = -1;
  if (posix_spawn(&pid, name, actions, attr, kCopy, environ) != 0 || pid <= 0) return -2;
  return waitpid(pid, &status, 0) == pid ? status : -3;
}
// What the child would do before it runs its program: it ends with 127.
int children_without_a_program(void) {
  struct action* actions;
  struct attr* attr;
  CHECK(spawn_status("/data/nothing", NULL, NULL) == 127 << 8 && spawn_status("/data/in.txt", NULL, NULL) == 127 << 8);
  CHECK(posix_spawn_file_actions_init(&actions) == 0 && posix_spawn_file_actions_addopen(&actions, 0, "/data/nothing", 0, 0) == 0);
  CHECK(spawn_status("/data/copy", &actions, NULL) == 127 << 8 && posix_spawn_file_actions_destroy(&actions) == 0);
  CHECK(posix_spawn_file_actions_init(&actions) == 0 && posix_spawn_file_actions_adddup2(&actions, 777, 0) == 0);
  CHECK(spawn_status("/data/copy", &actions, NULL) == 127 << 8 && posix_spawn_file_actions_destroy(&actions) == 0);
  CHECK(posix_spawn_file_actions_init(&actions) == 0 && posix_spawn_file_actions_addchdir_np(&actions, "/data/in.txt") == 0);
  CHECK(spawn_status("/data/copy", &actions, NULL) == 127 << 8 && posix_spawn_file_actions_destroy(&actions) == 0);
  CHECK(posix_spawnattr_init(&attr) == 0 && posix_spawnattr_setflags(&attr, 0x20) == 0 && posix_spawnattr_setschedpolicy(&attr, 1) == 0);
  CHECK(spawn_status("/data/copy", NULL, &attr) == 127 << 8 && posix_spawnattr_destroy(&attr) == 0);
  CHECK(system("exit 0") == 127 << 8);
  int pid;
  CHECK(posix_spawnp(&pid, "copy", NULL, NULL, kCopy, environ) == 0);  // not in PATH
  int status = 0;
  CHECK(wait(&status) == pid && status == 127 << 8);
  return 0;
}

int ends_of_children(void) {
  struct sigaction act = {4, ended, 0, NULL}, old;
  struct siginfo info;
  struct rusage usage;
  int first, second, status = 0;
  g_ended = 0;
  CHECK(sigaction(SIGCHLD, &act, &old) == 0);
  CHECK(posix_spawn(&first, "/data/stay", NULL, NULL, kCopy, environ) == 0 && posix_spawn(&second, "/data/stay", NULL, NULL, kCopy, environ) == 0);
  CHECK(first != second && kill(first, 0) == 0 && kill(first, SIGCONT) == 0 && waitpid(-1, NULL, WNOHANG) == 0);
  CHECK(waitid(P_ALL, 0, &info, WEXITED | WNOHANG) == 0 && info.signo == 0 && info.pid == 0);
  // A signal interrupts the wait.
  struct sigaction alarm = {0, ended, 0, NULL}, old_alarm;
  const struct itimerval soon = {{0, 0}, {0, 50000}};
  CHECK(sigaction(14, &alarm, &old_alarm) == 0 && setitimer(0, &soon, NULL) == 0);
  errno = 0;
  CHECK(waitpid(first, &status, 0) == -1 && errno == EINTR && sigaction(14, &old_alarm, NULL) == 0);
  g_ended = 0;
  CHECK(kill(first, SIGTERM) == 0);
  CHECK(waitid(P_PID, (unsigned)first, &info, WEXITED | WNOWAIT) == 0);
  CHECK(info.signo == SIGCHLD && info.code == 2 && info.pid == first && info.uid == getuid() && info.status == SIGTERM);
  CHECK(wait4(first, &status, 0, &usage) == first && status == SIGTERM && usage.user[1] >= 0);
  for (int i = 0; i < 300 && !g_ended; ++i) usleep(10000);
  CHECK(g_ended == 1 && g_info.code == 2 && g_info.pid == first && g_info.status == SIGTERM && g_info.uid == getuid());
  // A descriptor for the other.
  const int fd = pidfd_open(second, 0);
  struct pollfd p = {fd, 1, 0};
  CHECK(fd >= 0 && (fcntl(fd, 1) & 1) && poll(&p, 1, 0) == 0 && pidfd_send_signal(fd, 0, NULL, 0) == 0);
  errno = 0;
  CHECK(pidfd_getfd(fd, 1, 0) == -1 && errno == EPERM && pidfd_send_signal(fd, SIGKILL, NULL, 0) == 0);
  CHECK(poll(&p, 1, 10000) == 1 && p.revents == 1);
  CHECK(waitid(P_PIDFD, (unsigned)fd, &info, WEXITED) == 0 && info.pid == second && info.status == SIGKILL && close(fd) == 0);
  errno = 0;
  CHECK(waitid(P_ALL, 0, &info, WEXITED) == -1 && errno == ECHILD);
  errno = 0;
  CHECK(waitid(P_ALL, 0, &info, 0) == -1 && errno == EINVAL);
  errno = 0;
  CHECK(waitpid(-1, NULL, 0x40) == -1 && errno == EINVAL);
  // Nobody to wait for once SIGCHLD is ignored.
  struct sigaction ignored = {0, (void (*)(int, struct siginfo*, void*))1, 0, NULL};
  CHECK(sigaction(SIGCHLD, &ignored, NULL) == 0 && posix_spawn(&first, "/data/nothing", NULL, NULL, kCopy, environ) == 0);
  errno = 0;
  CHECK(waitpid(first, &status, 0) == -1 && errno == ECHILD && sigaction(SIGCHLD, &old, NULL) == 0);
  return 0;
}

int groups_and_itself(void) {
  struct attr* attr;
  int first, second, status = 0;
  CHECK(posix_spawnattr_init(&attr) == 0 && posix_spawnattr_setflags(&attr, 2) == 0);
  CHECK(posix_spawn(&first, "/data/stay", NULL, &attr, kCopy, environ) == 0 && posix_spawnattr_setpgroup(&attr, first) == 0);
  CHECK(posix_spawn(&second, "/data/stay", NULL, &attr, kCopy, environ) == 0);
  errno = 0;
  CHECK(waitpid(0, &status, WNOHANG) == -1 && errno == ECHILD && waitpid(-first, &status, WNOHANG) == 0);
  CHECK(kill(second, SIGKILL) == 0 && waitpid(-first, &status, 0) == second && status == SIGKILL);
  CHECK(kill(first, SIGKILL) == 0 && waitpid(-first, &status, 0) == first && posix_spawnattr_destroy(&attr) == 0);
  // This process's own descriptor.
  const int fd = pidfd_open(getpid(), 04000);
  struct pollfd p = {fd, 1, 0};
  CHECK(fd >= 0 && poll(&p, 1, 0) == 0);
  int ends[2];
  CHECK(pipe(ends) == 0);
  const int copy = pidfd_getfd(fd, ends[0], 0);
  CHECK(copy >= 0 && write(ends[1], "x", 1) == 1);
  char c = 0;
  CHECK(read(copy, &c, 1) == 1 && c == 'x' && close(copy) == 0 && close(ends[0]) == 0 && close(ends[1]) == 0);
  struct sigaction act = {4, ended, 0, NULL}, old;
  g_ended = 0;
  CHECK(sigaction(SIGUSR1, &act, &old) == 0 && pidfd_send_signal(fd, SIGUSR1, NULL, 0) == 0);
  for (int i = 0; i < 100 && !g_ended; ++i) usleep(10000);
  CHECK(g_ended == 1 && g_info.signo == SIGUSR1 && sigaction(SIGUSR1, &old, NULL) == 0);
  errno = 0;
  CHECK(pidfd_send_signal(fd, 0, NULL, 1) == -1 && errno == EINVAL);
  errno = 0;
  CHECK(pidfd_send_signal(1, 0, NULL, 0) == -1 && errno == EBADF && close(fd) == 0);
  errno = 0;
  CHECK(pidfd_open(0, 0) == -1 && errno == EINVAL);
  errno = 0;
  CHECK(pidfd_open(0x7ffffff0, 0) == -1 && errno == ESRCH);
  return 0;
}

// exec's errors: an application's process does not become another program (ENOSYS is this host's limit).
int exec_errors(void) {
  errno = 0;
  CHECK(execl("/data/nothing", "nothing", (char*)NULL) == -1 && errno == ENOENT);
  errno = 0;
  CHECK(execle("/data", "data", (char*)NULL, environ) == -1 && errno == 13);
  errno = 0;
  CHECK(execlp("", "nothing", "a", "b", "c", "d", "e", "f", (char*)NULL) == -1 && errno == ENOENT);
  errno = 0;
  CHECK(fexecve(99, kCopy, environ) == -1 && errno == EBADF);
  const int fd = open("/data/program", 0102, 0700);  // O_CREAT | O_RDWR
  errno = 0;
  CHECK(fd >= 0 && fexecve(fd, kCopy, environ) == -1 && errno == 38 && close(fd) == 0);
  // process_madvise needs CAP_SYS_NICE, which an application does not have.
  const int self = pidfd_open(getpid(), 0);
  struct { void* base; size_t size; } part = {&g_info, 0};
  errno = 0;
  CHECK(self >= 0 && process_madvise(self, &part, 1, 20, 0) == -1 && errno == EPERM);
  errno = 0;
  CHECK(process_madvise(self, &part, 1, 4, 0) == -1 && errno == EINVAL && close(self) == 0);
  errno = 0;
  CHECK(process_madvise(self, &part, 1, 20, 0) == -1 && errno == EBADF);
  return 0;
}
