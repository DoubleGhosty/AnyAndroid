#pragma once

// Shared pieces of the bionic shims (bionic.h): the attached process, errno, the symbol table
// builders, fatal errors and the System V va_list reader.

#include <atomic>
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <functional>
#include <limits>
#include <memory>
#include <optional>
#include <string>
#include <string_view>
#include <thread>
#include <type_traits>
#include <unordered_map>
#include <utility>
#include <vector>

#include "bionic/bionic.h"
#include "elf/elf_loader.h"  // AA_SYSV
#include "vfs/process_view.h"
#include "vfs/vfs.h"

namespace aa::bionic {

// Linux errno values the shims set (x86_64, asm-generic/errno-base.h and errno.h).
enum : int {
  kEPERM = 1, kENOENT = 2, kESRCH = 3, kEINTR = 4, kEIO = 5, kEBADF = 9, kEAGAIN = 11, kENOMEM = 12,
  kEACCES = 13, kEFAULT = 14, kEBUSY = 16, kEEXIST = 17, kENOTDIR = 20, kEISDIR = 21,
  kEINVAL = 22, kEMFILE = 24, kENOTTY = 25, kENOSPC = 28, kESPIPE = 29, kERANGE = 34, kEDEADLK = 35,
  kENAMETOOLONG = 36, kENOSYS = 38, kELOOP = 40, kEOVERFLOW = 75, kEILSEQ = 84,
};

Process& process();

inline void set_errno(int e) { error_number() = e; }

// Runs `work` under the process's lock: Process::locked, else the shims' own (core.cpp).
void with_process_lock(const std::function<void()>& work);
// Runs `f` under the process's lock, returning its result.
template <typename F>
auto under_lock(F f) -> decltype(f()) {
  SignalsDeferred deferred;
  decltype(f()) result{};
  with_process_lock([&] { result = f(); });
  return result;
}
// Returns -1 with errno set: the usual failure of a POSIX call.
inline int fail(int e) {
  set_errno(e);
  return -1;
}

// Ends the process the way bionic would (abort, FORTIFY, assertion): the attached fatal handler.
[[noreturn]] void fatal(const std::string& message);
// bionic's __fortify_fatal: "FORTIFY: " then the message.
[[noreturn]] void fortify_fatal(const std::string& message);
// bionic's __check_count and __check_buffer_access: `access` is "write into" or "read from".
void check_count(const char* function, const char* what, size_t n);
void check_access(const char* function, const char* access, size_t n, size_t buffer);

// One symbol table per family (string.cpp, stdio.cpp...), merged by lookup().
using Table = std::unordered_map<std::string_view, void*>;
void add_memory(Table& t);
void add_string(Table& t);
void add_stdlib(Table& t);
void add_math(Table& t);
void add_math_long(Table& t);  // math.cpp's, after its own
void add_stdio(Table& t);
void add_print(Table& t);
void add_memory_streams(Table& t);
void flush_streams();  // stdio.cpp: fflush(NULL)
void add_files(Table& t);
void add_paths(Table& t);
void add_directories(Table& t);
void add_file_tree(Table& t);
void add_glob(Table& t);
void add_terminals(Table& t);
void add_threads(Table& t);
// pthread.cpp: a detached thread with `attributes` (a pthread_attr_t; null: none), or the error.
int start_detached_thread(const void* attributes, void*(AA_SYSV* start)(void*), void* arg);
void add_barriers(Table& t);
void add_search(Table& t);
void add_random(Table& t);
// qsort (stdlib.cpp), whose comparator is the .so's.
void sort_items(void* items, size_t count, size_t size, int(AA_SYSV* compare)(const void*, const void*));
void add_options(Table& t);
void add_system(Table& t);
void add_users(Table& t);
void add_time(Table& t);
void add_timers(Table& t);
void add_kernel(Table& t);
// time.cpp: a CPU clock (its id) in nanoseconds, -1 for one that is not there.
int64_t cpu_clock_nanos(int id);
void add_calendar(Table& t);
// bionic's struct tm on LP64, and strftime's text for it (calendar.cpp).
struct Tm {
  int tm_sec, tm_min, tm_hour, tm_mday, tm_mon, tm_year, tm_wday, tm_yday, tm_isdst;
  int64_t tm_gmtoff;
  const char* tm_zone;
};
std::string format_date(const char* format, const Tm& t);
void add_log(Table& t);
// core.cpp: android_set_abort_message.
void set_abort_message(const char* message);
// log.cpp: the logger, the aborter and the minimum priority that the process before had set.
void forget_loggers();
// log.cpp: a message of the shims themselves in the application's log (priority as android/log.h).
void shim_log(int priority, const char* tag, std::string message);
// log.cpp: LOG_ALWAYS_FATAL, the platform's way out of a misuse: the message in the log, then abort.
[[noreturn]] void log_fatal(const char* tag, const std::string& message);
void add_cfi(Table& t);
void add_dl(Table& t);
// signals.cpp: from now on a fault of an x86_64 library is a signal, or the end of the process.
void watch_library_faults();
// signals.cpp: whether AArch64 code called the host on this thread.
bool called_by_aarch64();
// signals.cpp: where the function of the host that AArch64 code called on this thread returns to, 0 without such code.
uintptr_t aarch64_return_address();
// dl.cpp: the library whose image holds `address` and the offset there, "libfoo.so+0x1234 (symbol+16)"; empty for
// no library. Without the process's lock: for a crash report.
std::string code_place(uint64_t address);
void add_scan(Table& t);
void add_pthread(Table& t);
void add_mman(Table& t);
void add_net(Table& t);
void add_resolver(Table& t);
void add_netdb(Table& t);
void add_platform(Table& t);
void add_unwind(Table& t);
// platform.cpp: the details registered for a crash report, one line each; what a thread's end does after its keys.
std::string crash_details();
void end_of_thread();
// What the libraries registered there, for a new process (attach): they are gone.
void forget_registered();
// core.cpp: what mallopt(M_DECAY_TIME) set last.
bool decay_time_enabled();
// netdb.cpp: the lines of the image's /system/etc/hosts; `family` is Linux's, the first name the official one.
struct HostsEntry {
  int family;
  uint8_t address[16];
  std::vector<std::string> names;
};
std::vector<HostsEntry> hosts_entries();
void add_process(Table& t);
// sched_setscheduler's checks (process.cpp): the errno, or 0.
int scheduling_error(int policy, int priority);
void add_children(Table& t);
void add_syscalls(Table& t);
// children.cpp: waitpid; `f` called when a child ends, from any thread, or now (false: no such child); a
// signal for a child (false: no such child).
int wait_for_child(int pid, int* status);
bool when_child_ends(int pid, std::function<void()> f);
bool signal_child(int pid, int sig);
// execve: does not return once the program at `path` has replaced this one, else its errno.
int replace_program(const std::string& path, char* const* argv, char* const* environment);
// The process of a descriptor of pidfd_open (net.cpp), or -1.
int process_of_pidfd(int fd);
// execvpe's search of PATH (files.cpp): `attempt` gives the errno for each path, 0 to stop; the errno left.
int search_program(const char* name, const std::function<int(const std::string&)>& attempt);
void add_signals(Table& t);
// signals.cpp: a signal for the thread `tid` (pthread_kill, pthread_sigqueue with its value; the error
// returned), and SIGABRT's handler before abort ends the process.
int signal_thread(uint32_t tid, int sig);
int signal_thread(uint32_t tid, int sig, uint64_t value);
void raise_abort();
// How many signal handlers have run on the calling thread: a wait that sees it change returns EINTR.
uint64_t handled_signals();
// Waits with the thread's signal mask replaced by `mask` (ppoll, pselect, epoll_pwait; null: as it
// is): `wait` looks for up to the milliseconds it is given and returns its result, 0 for none yet;
// EINTR once a handler has run. `timeout` in nanoseconds, below 0 for none.
int wait_with_mask(const uint64_t* mask, int64_t timeout, const std::function<int(int)>& wait);
// Sleeps `nanos`, or until a signal handler has run: what was left of it then, else 0.
int64_t interruptible_sleep(int64_t nanos);
// A timer whose signal is sent at most once at a time (timers.cpp): the expirations that find it still
// pending are counted in `overrun`, which the signal taken reports and moves to `last_overrun`.
struct TimerEvent {
  int id = 0;
  std::atomic<bool> queued{false};
  std::atomic<int> overrun{0}, last_overrun{0};
};
// A signal of the kernel, for the thread `tid` or the process (0; `first` is asked first); `about`: the
// process it tells of (SIGCHLD).
int signal_from_kernel(uint32_t tid, uint32_t first, int sig, int32_t code, uint64_t value,
                       std::shared_ptr<TimerEvent> timer, int about = 0);
bool signal_ignored_by_default(int sig);
bool child_signal_ignored();  // SIGCHLD: SIG_IGN or SA_NOCLDWAIT
// The threads that signals know, and the caller, which they know from then on.
std::vector<uint32_t> signal_threads();
uint32_t signal_self();
// The caller's signal mask, which a thread it makes starts with.
uint64_t signal_mask();
void set_signal_mask(uint64_t mask);
// A thread of the shims' own that no signal is delivered to.
template <typename F>
std::thread quiet_thread(F f) {
  return std::thread([f = std::move(f)]() mutable {
    set_signal_mask(~uint64_t(0));
    f();
  });
}
// signalfd (net.cpp): told, from any thread, that the pending signals may have changed; whether one of
// `wanted` is pending; one taken for the caller, its siginfo_t (128 bytes) written, 0 without one.
struct SignalWatcher {
  virtual ~SignalWatcher() = default;
  virtual void pending_signals_changed() = 0;
};
void watch_signals(const std::shared_ptr<SignalWatcher>& watcher);
bool signal_pending(uint64_t wanted);
int take_signal(uint64_t wanted, void* info);
void add_zlib(Table& t);
void add_gzfile(Table& t);
void add_regex(Table& t);
void add_jnigraphics(Table& t);
void add_looper(Table& t);
void add_performance(Table& t);
void add_multinetwork(Table& t);
void add_choreographer(Table& t);
// looper.cpp: the calling thread's ALooper (null when it has none), and `work` run on the thread of
// a looper once the monotonic clock reaches `due` (nanoseconds; 0: at once), as a message or a
// descriptor's callback; false when its Java Looper has quit.
void* looper_for_thread();
bool run_on_looper(void* looper, int64_t due, std::function<void()> work);
// __cxa_finalize(nullptr): every exit handler, before exit() ends the process (stdlib.cpp).
void run_exit_handlers();
// process.cpp: exit(), _exit(), and getprogname().
[[noreturn]] void exit_process(int status);
[[noreturn]] void end_process(int status);
const char* program_name();
// warnx (stdio_print.cpp): the program's name, then `message`, on standard error.
void warn_line(const std::string& message);
// Text on standard error as one write, standard output flushed first.
void complain(const std::string& text);
// An exit handler of the whole process (__cxa_atexit with no DSO), and environ as it is now.
void add_exit_handler(void(AA_SYSV* fn)(void*), void* arg);
char** current_environ();
// environ and getenv from Process::environment (attach).
void seed_environment();
void add_wide(Table& t);
void add_iconv(Table& t);
void add_locale(Table& t);  // last: its *_l aliases name the other tables' functions
bool wide_space(uint32_t c);  // wide.cpp: iswspace

template <typename F>
void* addr(F f) {
  return reinterpret_cast<void*>(f);
}

// A host function whose signature means the same to the .so (no long, no va_list, no callback),
// called from the .so through a System V entry point.
template <auto F>
struct Sysv;
template <class R, class... A, R (*F)(A...)>
struct Sysv<F> {
  static R AA_SYSV call(A... args) { return F(args...); }
};
template <class R, class... A, R (*F)(A...) noexcept>
struct Sysv<F> {
  static R AA_SYSV call(A... args) { return F(args...); }
};
#define WRAP(fn) ::aa::bionic::addr(&::aa::bionic::Sysv<fn>::call)

// Runs `f` on the VFS, under the process's lock (Process::locked); a VfsError becomes errno and
// `failure`, and so does a call the lock could not finish (EIO: the runtime is shutting down).
// errno is set after the lock is released: it is the calling thread's.
template <typename R, typename F>
R on_vfs(R failure, F f) {
  R result = failure;
  int err = kEIO;  // until `work` finishes
  SignalsDeferred deferred;
  with_process_lock([&] {
    vfs::Vfs* const v = process().vfs;
    err = v ? 0 : kENOENT;
    if (!v) return;
    try {
      result = f(*v);
    } catch (const vfs::VfsError& e) {
      err = e.err;
    } catch (const std::exception&) {
      err = kEIO;
    } catch (...) {  // ThreadKill: the lock catches it, the call fails
      err = kEIO;
      throw;
    }
  });
  if (err) {
    set_errno(err);
    return failure;
  }
  return result;
}

// Sockets (net.cpp): fcntl(F_SETFL)'s O_NONBLOCK on a socket; read and write of a socket without
// the process's lock (-2 when `fd` is not a socket).
void socket_status_flags(int fd, int flags);
int64_t socket_read(int fd, void* buf, size_t n);
int64_t socket_write(int fd, const void* buf, size_t n);
int64_t socket_vector(int fd, const void* iov, int count, bool write);  // readv, writev: struct iovec
// net.cpp: a connected pair of loopback stream sockets (Windows SOCKETs), false on failure.
bool loopback_socket_pair(uintptr_t out[2]);

// The calling thread's thread-specific data destructors, as at the end of a thread (threads.cpp).
void run_key_destructors();  // and the rest of a thread's end: thread_local objects before, TLS blocks after

// malloc as the .so's (errno ENOMEM on failure): memory the .so may free().
void* allocate(size_t n);
void* reallocate(void* p, size_t n);

// --- System V va_list (x86_64 psABI 3.5.7) -----------------------------------------------------
// What a va_list of the .so is: a pointer to this structure. The register save area holds rdi,
// rsi, rdx, rcx, r8, r9 (48 bytes) then xmm0-xmm7 (16 bytes each).
struct SysvVaList {
  uint32_t gp_offset;
  uint32_t fp_offset;
  uint8_t* overflow_arg_area;
  uint8_t* reg_save_area;
};

// The next INTEGER-class argument (int, long, pointers): 8 bytes.
inline uint64_t va_next_gp(SysvVaList* ap) {
  uint64_t v;
  if (ap->gp_offset <= 48 - 8) {
    std::memcpy(&v, ap->reg_save_area + ap->gp_offset, 8);
    ap->gp_offset += 8;
  } else {
    std::memcpy(&v, ap->overflow_arg_area, 8);
    ap->overflow_arg_area += 8;
  }
  return v;
}

// The next double (SSE class, 8 bytes in a 16-byte register slot).
inline double va_next_double(SysvVaList* ap) {
  double v;
  if (ap->fp_offset <= 176 - 16) {
    std::memcpy(&v, ap->reg_save_area + ap->fp_offset, 8);
    ap->fp_offset += 16;
  } else {
    std::memcpy(&v, ap->overflow_arg_area, 8);
    ap->overflow_arg_area += 8;
  }
  return v;
}

// The va_list of a variadic shim (inside an AA_SYSV function only), as the .so's own va_list.
// The va_list's address escapes (the empty asm): GCC's stdarg pass sees no va_arg, since the
// shims read the structure themselves, and would otherwise save no argument register at all.
#define AA_SYSV_VA_START(list, last)                \
  __builtin_sysv_va_list list;                      \
  __builtin_sysv_va_start(list, last);              \
  __asm__ volatile("" : : "r"(&(list)[0]) : "memory")
#define AA_SYSV_VA_PTR(list) reinterpret_cast<::aa::bionic::SysvVaList*>(&(list)[0])
#define AA_SYSV_VA_END(list) __builtin_sysv_va_end(list)

// strtol, strtoul, wcstol... as bionic's StrToI (strtol.cpp at android-17.0.0_r1): "0b" too, a
// prefix only before a digit, EINVAL for an impossible base, ERANGE with the type's bound.
template <typename T, typename Char>
T parse_integer(const Char* s, Char** end, int base) {
  constexpr bool is_signed = std::is_signed_v<T>;
  if (base < 0 || base == 1 || base > 36) {
    if (end) *end = const_cast<Char*>(s);
    set_errno(kEINVAL);
    return 0;
  }
  const auto digit = [](Char c) -> int {
    if (c >= Char('0') && c <= Char('9')) return int(c) - '0';
    if (c >= Char('a') && c <= Char('z')) return int(c) - 'a' + 10;
    return c >= Char('A') && c <= Char('Z') ? int(c) - 'A' + 10 : 36;
  };
  const Char* p = s;
  while (*p == Char(' ') || (*p >= Char(9) && *p <= Char(13))) ++p;
  const bool negative = *p == Char('-');
  if (negative || *p == Char('+')) ++p;
  if (*p == Char('0')) {
    if ((base == 0 || base == 16) && (p[1] == Char('x') || p[1] == Char('X')) && digit(p[2]) < 16) p += 2, base = 16;
    else if ((base == 0 || base == 2) && (p[1] == Char('b') || p[1] == Char('B')) && digit(p[2]) < 10) p += 2, base = 2;
    else if (base == 0) base = 8;
  } else if (base == 0) {
    base = 10;
  }
  uint64_t value = 0;
  bool any = false, overflow = false;
  for (int d; (d = digit(*p)) < base; ++p) {
    any = true;
    overflow |= __builtin_mul_overflow(value, uint64_t(base), &value) || __builtin_add_overflow(value, uint64_t(d), &value);
  }
  if (end) *end = const_cast<Char*>(any ? p : s);
  if constexpr (is_signed) {
    const uint64_t most = uint64_t(std::numeric_limits<T>::max()) + (negative ? 1 : 0);
    if (overflow || value > most) {
      set_errno(kERANGE);
      return negative ? std::numeric_limits<T>::min() : std::numeric_limits<T>::max();
    }
  } else if (overflow) {
    set_errno(kERANGE);
    return std::numeric_limits<T>::max();
  }
  return T(negative ? 0 - value : value);
}

// What /proc shows (process_view.cpp): each asked where it is kept.
std::string current_directory();                       // paths.cpp
const std::vector<std::string>& program_arguments();   // process.cpp
vfs::ResourceLimit resource_limit(int resource);       // process.cpp
uint32_t umask_now();                                  // files.cpp

// A variable of the process's environment (stdlib.cpp).
std::optional<std::string> environment_value(const char* name);
// A system property (Process::property; process.cpp).
std::optional<std::string> property_value(const std::string& key);

// Descriptors on the process's VFS (files.cpp), for stdio: -1 with errno on failure.
int fd_open(const char* path, int flags, uint32_t mode);
int64_t fd_read(int fd, void* buf, size_t n);
int64_t fd_write(int fd, const void* buf, size_t n);
int fd_close(int fd);
int64_t fd_seek(int fd, int64_t offset, int whence);
int fd_flags(int fd);  // F_GETFL, F_SETFL
int fd_set_flags(int fd, int flags);
int fd_duplicate(int fd, int to);  // dup2
int fd_unlink(const char* path);
constexpr int kO_CLOEXEC = 02000000;  // no exec here: accepted, without effect

// mktemp.c's templates: the X's (six at least) before the last `suffix` characters of `path` are
// replaced by letters and digits until the name is free (kName), or the file (its descriptor, open
// with `flags` too) or the directory is created. -1 with errno.
enum class Temporary { kName, kFile, kDirectory };
int make_temporary(char* path, int suffix, Temporary kind, int flags);

// printf formatting as bionic's vfprintf and vfwprintf do it, arguments taken from a System V va_list
// (format.cpp): the characters, the first `limit` of them appended to `text`, and how many there
// are, or -1 with errno. A %n aborts ("FORTIFY: %n not allowed on Android").
int format(std::string& text, const char* fmt, SysvVaList* ap, size_t limit = SIZE_MAX);
int format(std::u32string& text, const char32_t* fmt, SysvVaList* ap, size_t limit = SIZE_MAX);
std::string format(const char* fmt, SysvVaList* ap);  // what could be written
// mbstate_t on LP64: four bytes of the sequence so far, four reserved.
struct MbState {
  uint8_t seq[4];
  uint8_t reserved[4];
};
// locale.cpp: mbrtowc on a new state: the length read (0 for NUL), size_t(-1) when invalid with
// EILSEQ, size_t(-2) when cut short.
size_t decode_utf8(char32_t* c, const char* s, size_t n);
size_t decode_utf8(char32_t* c, const char* s, size_t n, MbState* state);
// wcrtomb on a new state: the bytes written (4 at most), size_t(-1) with EILSEQ.
size_t encode_utf8(char* s, char32_t c);

// strerror's text for a Linux errno, as bionic's (strerror.cpp).
const char* error_text(int e);
const char* errno_name(int e);  // strerrorname_np: "ENOENT"

}  // namespace aa::bionic
