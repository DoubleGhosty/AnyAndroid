// The child processes of native code: posix_spawn (spawn.cpp at android-17.0.0_r1), wait, waitpid, wait4 and
// waitid, SIGCHLD. A child is a program of the application (Process::start_program), a Windows process of its
// own. What spawn.cpp does between fork and exec is worked out here instead: the file actions on a table of
// the child's descriptors, of which it receives the first three, as pipes relayed from and to this process's
// descriptors; the attributes only for their errors and the process group (its signal mask and scheduling
// are those of any new process). As with bionic, posix_spawn succeeds once there is a child: one that could
// not start its program ends with status 127.
#include <windows.h>

#include <algorithm>
#include <atomic>
#include <chrono>
#include <condition_variable>
#include <cstdint>
#include <cstdlib>
#include <cstring>
#include <functional>
#include <map>
#include <memory>
#include <mutex>
#include <optional>
#include <string>
#include <thread>
#include <utility>
#include <vector>

#include "bionic/files.h"
#include "internal.h"

namespace aa::bionic {

namespace {

constexpr int kECHILD = 10, kNoProgram = 127;
constexpr int kSigKill = 9, kSigChld = 17;
constexpr int32_t kCldExited = 1, kCldKilled = 2;

// --- The children ---------------------------------------------------------------------------------------

struct Child {
  int pid = 0, group = 0;
  HANDLE process = nullptr;  // null: a child that never started its program
  bool ended = false;
  int code = 0, status = 0;  // si_code and si_status
  std::vector<std::function<void()>> when_ended;
  ~Child() {
    if (process) CloseHandle(process);
  }
};
std::mutex g_lock;
std::condition_variable g_changed;
std::map<int, std::shared_ptr<Child>>& children() {
  static auto* m = new std::map<int, std::shared_ptr<Child>>;
  return *m;
}

// How a program ended, by its Windows exit code: a signal of these shims, a fault, or exit's status.
void set_ending(Child& c, DWORD code) {
  c.code = kCldKilled;
  if ((code & ~0x7fu) == kKilledBySignal) c.status = int(code & 0x7f);
  else if (code == STATUS_ACCESS_VIOLATION || code == STATUS_STACK_OVERFLOW) c.status = 11;                     // SIGSEGV
  else if (code == STATUS_ILLEGAL_INSTRUCTION || code == STATUS_PRIVILEGED_INSTRUCTION) c.status = 4;           // SIGILL
  else if (code == STATUS_INTEGER_DIVIDE_BY_ZERO) c.status = 8;                                                 // SIGFPE
  else if (code == STATUS_STACK_BUFFER_OVERRUN) c.status = 6;                                                   // SIGABRT
  else c.code = kCldExited, c.status = int(code & 0xff);
}

void ended(const std::shared_ptr<Child>& child, DWORD code) {
  std::vector<std::function<void()>> told;
  {
    std::lock_guard<std::mutex> guard(g_lock);
    set_ending(*child, code);
    child->ended = true;
    told = std::move(child->when_ended);
    if (child_signal_ignored()) children().erase(child->pid);  // SIG_IGN, SA_NOCLDWAIT: nobody will wait for it
  }
  g_changed.notify_all();
  for (const auto& f : told) f();
  signal_from_kernel(0, 0, kSigChld, child->code, uint32_t(child->status), nullptr, child->pid);
}

// --- Their streams ----------------------------------------------------------------------------------------

struct PollFd {
  int32_t fd;
  int16_t events, revents;
};
constexpr int16_t kPollIn = 1, kPollOut = 4;
bool poll_fd(int fd, int16_t events, int milliseconds) {
  static const auto poll = reinterpret_cast<int(AA_SYSV*)(PollFd*, uint64_t, int)>(lookup("poll"));
  PollFd p{fd, events, 0};
  return poll(&p, 1, milliseconds) != 0;
}

struct Relay {
  std::thread thread;
  std::shared_ptr<std::atomic<bool>> done = std::make_shared<std::atomic<bool>>(false);
};

// From the child's pipe to `fd`, a descriptor of the relay's own, until the child's end closes.
void relay_out(HANDLE pipe, int fd) {
  std::vector<char> buffer(1 << 16);
  DWORD got = 0;
  while (ReadFile(pipe, buffer.data(), DWORD(buffer.size()), &got, nullptr) && got) {
    for (DWORD sent = 0; sent < got;) {
      const int64_t n = fd_write(fd, buffer.data() + sent, got - sent);
      if (n > 0) sent += DWORD(n);
      else if (n < 0 && error_number() == kEAGAIN) poll_fd(fd, kPollOut, 100);
      else return;  // nobody reads: the child's next write fails
    }
  }
}
// From `fd` to the child's pipe, until the end of the file or of the child.
void relay_in(HANDLE pipe, int fd, HANDLE process) {
  std::vector<char> buffer(1 << 16);
  while (WaitForSingleObject(process, 0) == WAIT_TIMEOUT) {
    if (!poll_fd(fd, kPollIn, 100)) continue;
    const int64_t n = fd_read(fd, buffer.data(), buffer.size());
    if (n < 0 && error_number() == kEAGAIN) continue;
    if (n <= 0) return;
    for (int64_t sent = 0; sent < n;) {
      DWORD written = 0;
      if (!WriteFile(pipe, buffer.data() + sent, DWORD(n - sent), &written, nullptr)) return;
      sent += written;
    }
  }
}

// A thread of the shims' own that no signal is delivered to.
template <typename F>
std::thread quiet_thread(F f) {
  return std::thread([f = std::move(f)]() mutable {
    set_signal_mask(~uint64_t(0));
    f();
  });
}

HANDLE inheritable(HANDLE h) {
  HANDLE copy = nullptr;
  if (!h || h == INVALID_HANDLE_VALUE) return nullptr;
  return DuplicateHandle(GetCurrentProcess(), h, GetCurrentProcess(), &copy, 0, TRUE, DUPLICATE_SAME_ACCESS) ? copy : nullptr;
}

// A standard stream of the child: its handle, and what this process does with it meanwhile.
struct Stream {
  HANDLE child = nullptr, here = nullptr;
  int fd = -1;
  Stream() = default;
  Stream(const Stream&) = delete;
  Stream& operator=(const Stream&) = delete;
  ~Stream() {
    if (child) CloseHandle(child);
    if (here) CloseHandle(here);
    if (fd >= 0) fd_close(fd);
  }
};
bool open_stream(Stream& s, int which, int source) {
  if (source < 0) return true;  // closed
  if (source <= 2) {
    s.child = inheritable(GetStdHandle(source == 0 ? STD_INPUT_HANDLE : source == 1 ? STD_OUTPUT_HANDLE : STD_ERROR_HANDLE));
    return true;
  }
  constexpr int kOutOfTheWay = 512;
  s.fd = on_vfs(-1, [&](vfs::Vfs& v) { return v.dup_from(source, kOutOfTheWay, true); });
  if (s.fd < 0) return true;  // a descriptor that is not open
  HANDLE reads = nullptr, writes = nullptr;
  if (!CreatePipe(&reads, &writes, nullptr, 1 << 16)) return false;
  s.child = which == 0 ? reads : writes;
  s.here = which == 0 ? writes : reads;
  SetHandleInformation(s.child, HANDLE_FLAG_INHERIT, HANDLE_FLAG_INHERIT);
  return true;
}

// Follows a child to its end: its last output delivered first, as what is in a pipe when a process ends
// (a program of its own that outlives it may hold the pipe: a few seconds at most).
void follow(const std::shared_ptr<Child>& child, Stream (&streams)[3]) {
  std::vector<Relay> relays(3);
  for (int i = 0; i < 3; ++i) {
    if (!streams[i].here) continue;
    const HANDLE pipe = std::exchange(streams[i].here, nullptr);
    const int fd = std::exchange(streams[i].fd, -1);
    relays[size_t(i)].thread = quiet_thread([pipe, fd, i, child, done = relays[size_t(i)].done] {
      if (i == 0) relay_in(pipe, fd, child->process);
      else relay_out(pipe, fd);
      CloseHandle(pipe);
      fd_close(fd);
      *done = true;
    });
  }
  quiet_thread([child, relays = std::move(relays)]() mutable {
    WaitForSingleObject(child->process, INFINITE);
    for (int waited = 0; waited < 5000; waited += 2) {
      if (std::all_of(relays.begin() + 1, relays.end(), [](const Relay& r) { return !r.thread.joinable() || *r.done; })) break;
      Sleep(2);
    }
    for (Relay& r : relays) {
      if (r.thread.joinable()) r.thread.detach();
    }
    DWORD code = 0;
    GetExitCodeProcess(child->process, &code);
    ended(child, code);
  }).detach();
}

// --- posix_spawn ------------------------------------------------------------------------------------------

struct Action {
  enum What { kOpen, kClose, kDup2, kChdir, kFchdir } what;
  int fd, new_fd;
  std::string path;
  int flags;
  uint32_t mode;
};
using Actions = std::vector<Action>;  // what a posix_spawn_file_actions_t points to
struct Attributes {                   // and a posix_spawnattr_t
  int16_t flags = 0;
  int group = 0, priority = 0, policy = 0;
  uint64_t mask = 0, defaults = 0;
};
constexpr int kSetGroup = 2, kSetParam = 0x10, kSetScheduler = 0x20, kKnownFlags = 0x1ff;

// The child's descriptors as its actions leave them: the one of this process behind each, -1 for a closed one.
struct Descriptors {
  std::map<int, int> changed;
  std::vector<int> opened;
  std::string directory;
  ~Descriptors() {
    for (const int fd : opened) fd_close(fd);
  }
  bool is_open(int fd) const {
    return fd <= 2 || on_vfs(false, [&](vfs::Vfs& v) { return v.is_open(fd); });
  }
  // This process's descriptor for the child's `fd`: its own when no action touched it.
  int behind(int fd) const {
    const auto it = changed.find(fd);
    const int source = it == changed.end() ? fd : it->second;
    return source >= 0 && is_open(source) ? source : -1;
  }
  bool enter(const std::string& path) {
    const std::string to = vfs::Vfs::normalize(path, directory);
    const bool there = on_vfs(false, [&](vfs::Vfs& v) { return v.stat(to, true).type == vfs::NodeType::kDirectory; });
    if (there) directory = to;
    return there;
  }
  bool apply(const Action& a) {  // false where spawn.cpp's child ends with 127
    switch (a.what) {
      case Action::kOpen: {
        const int fd = fd_open(vfs::Vfs::normalize(a.path, directory).c_str(), a.flags, a.mode);
        if (fd < 0) return false;
        opened.push_back(fd);
        changed[a.new_fd] = fd;
        return true;
      }
      case Action::kClose: changed[a.fd] = -1; return true;
      case Action::kDup2: {
        const int source = behind(a.fd);
        if (source >= 0) changed[a.new_fd] = source;
        return source >= 0;
      }
      case Action::kChdir: return enter(a.path);
      case Action::kFchdir: {
        const int source = behind(a.fd);
        return source > 2 && enter(on_vfs(std::string("?"), [&](vfs::Vfs& v) { return v.fd_path(source); }));
      }
    }
    return false;
  }
};

bool group_exists(int group) {
  std::lock_guard<std::mutex> guard(g_lock);
  return std::any_of(children().begin(), children().end(), [&](const auto& c) { return c.second->group == group; });
}

std::vector<std::string> strings(char* const* list) {
  std::vector<std::string> out;
  for (; list && *list; ++list) out.emplace_back(*list);
  return out;
}

// The process that runs the program at `path`, with `streams`; null with execve's errno.
HANDLE run(const std::string& path, const std::string& directory, char* const* argv, char* const* environment,
           const Stream (&streams)[3], int& error) {
  Program program;
  program.path = vfs::Vfs::normalize(path, directory);
  program.arguments = strings(argv);
  program.environment = strings(environment ? environment : current_environ());
  program.directory = directory;
  for (int i = 0; i < 3; ++i) program.streams[i] = streams[i].child;
  error = kEACCES;
  return under_lock([&] { return process().start_program(program, error); });
}

// The process that runs the program, null for a child that ends with 127.
HANDLE start(const std::string& name, bool search, const Actions* actions, const Attributes& a, char* const* argv,
             char* const* environment, Stream (&streams)[3]) {
  if (a.flags & kSetGroup && a.group != 0 && !group_exists(a.group)) return nullptr;
  if (a.flags & kSetScheduler && scheduling_error(a.policy, a.priority)) return nullptr;
  if (!(a.flags & kSetScheduler) && a.flags & kSetParam && a.priority) return nullptr;
  Descriptors table;
  table.directory = absolute(".");
  if (actions) {
    for (const Action& action : *actions) {
      if (!table.apply(action)) return nullptr;
    }
  }
  for (int i = 0; i < 3; ++i) {
    if (!open_stream(streams[i], i, table.behind(i))) return nullptr;
  }
  HANDLE child = nullptr;
  const auto attempt = [&](const std::string& path) {  // exec's error, 0 for a program that runs
    int error = 0;
    child = run(path, table.directory, argv, environment, streams, error);
    return child ? 0 : error;
  };
  if (search) search_program(name.c_str(), attempt);
  else if (!name.empty()) attempt(name);
  return child;
}

int spawn(int* pid, const char* name, const Actions* const* actions, const Attributes* const* attributes,
          char* const* argv, char* const* environment, bool search) {
  if (!process().start_program) return kENOSYS;
  const Attributes a = attributes ? **attributes : Attributes{};
  Stream streams[3];
  auto child = std::make_shared<Child>();
  const int saved = error_number();
  child->process = start(name ? name : "", search, actions ? *actions : nullptr, a, argv, environment, streams);
  set_errno(saved);
  // A child without a process has an identifier no Windows process has: those are multiples of 4.
  static std::atomic<int> next_pid{0x400001};
  child->pid = child->process ? int(GetProcessId(child->process)) : next_pid.fetch_add(4);
  child->group = a.flags & kSetGroup ? (a.group ? a.group : child->pid) : int(GetCurrentProcessId());
  {
    SignalsDeferred deferred;
    std::lock_guard<std::mutex> guard(g_lock);
    children()[child->pid] = child;
  }
  if (pid) *pid = child->pid;
  for (Stream& s : streams) {
    if (s.child) CloseHandle(std::exchange(s.child, nullptr));
  }
  if (child->process) follow(child, streams);
  else ended(child, kNoProgram);
  return 0;
}
int AA_SYSV bi_posix_spawn(int* pid, const char* path, const Actions* const* actions, const Attributes* const* attributes,
                           char* const* argv, char* const* environment) {
  return spawn(pid, path, actions, attributes, argv, environment, false);
}
int AA_SYSV bi_posix_spawnp(int* pid, const char* file, const Actions* const* actions, const Attributes* const* attributes,
                            char* const* argv, char* const* environment) {
  return spawn(pid, file, actions, attributes, argv, environment, true);
}

int AA_SYSV bi_attr_init(Attributes** attr) {
  *attr = new Attributes;
  return 0;
}
int AA_SYSV bi_attr_destroy(Attributes** attr) {
  delete std::exchange(*attr, nullptr);
  return 0;
}
int AA_SYSV bi_attr_setflags(Attributes** attr, int16_t flags) {
  if (flags & ~kKnownFlags) return kEINVAL;
  (*attr)->flags = flags;
  return 0;
}
template <auto Field, typename T>
int AA_SYSV bi_attr_set(Attributes** attr, T value) {
  (*attr)->*Field = value;
  return 0;
}
template <auto Field, typename T>
int AA_SYSV bi_attr_set_from(Attributes** attr, const T* value) {
  (*attr)->*Field = *value;
  return 0;
}
template <auto Field, typename T>
int AA_SYSV bi_attr_get(const Attributes* const* attr, T* value) {
  *value = (*attr)->*Field;
  return 0;
}

int AA_SYSV bi_actions_init(Actions** actions) {
  *actions = new Actions;
  return 0;
}
int AA_SYSV bi_actions_destroy(Actions** actions) {
  delete std::exchange(*actions, nullptr);
  return 0;
}
int AA_SYSV bi_actions_addopen(Actions** actions, int fd, const char* path, int flags, uint32_t mode) {
  if (fd < 0) return kEBADF;
  (*actions)->push_back({Action::kOpen, -1, fd, path, flags, mode});
  return 0;
}
int AA_SYSV bi_actions_addclose(Actions** actions, int fd) {
  if (fd < 0) return kEBADF;
  (*actions)->push_back({Action::kClose, fd, -1, {}, 0, 0});
  return 0;
}
int AA_SYSV bi_actions_adddup2(Actions** actions, int fd, int new_fd) {
  if (fd < 0 || new_fd < 0) return kEBADF;
  (*actions)->push_back({Action::kDup2, fd, new_fd, {}, 0, 0});
  return 0;
}
int AA_SYSV bi_actions_addchdir(Actions** actions, const char* path) {
  (*actions)->push_back({Action::kChdir, -1, -1, path, 0, 0});
  return 0;
}
int AA_SYSV bi_actions_addfchdir(Actions** actions, int fd) {
  if (fd < 0) return kEBADF;
  (*actions)->push_back({Action::kFchdir, fd, -1, {}, 0, 0});
  return 0;
}

// system (system.cpp): the shell of the image is not run (start_program refuses it): the status of a child
// that ends with 127. system(NULL) asks whether there is one.
int AA_SYSV bi_system(const char* command) {
  if (!command) return 0;
  const char* argv[] = {"sh", "-c", "--", command, nullptr};
  int pid = 0;
  if (const int e = spawn(&pid, "/system/bin/sh", nullptr, nullptr, const_cast<char* const*>(argv), nullptr, false)) return fail(e);
  int status = 0;
  int r;
  do r = wait_for_child(pid, &status);
  while (r == -1 && error_number() == kEINTR);
  return r == -1 ? -1 : status;
}

// --- wait ---------------------------------------------------------------------------------------------------

constexpr unsigned kNoHang = 1, kStopped = 2, kExited = 4, kContinued = 8, kNoWait = 0x1000000;
constexpr unsigned kCloneOptions = 0xe0000000;  // __WNOTHREAD, __WALL, __WCLONE

struct Rusage {
  int64_t user_sec, user_usec, system_sec, system_usec, max_rss, rest[13];
};
static_assert(sizeof(Rusage) == 144);
void usage_of(const Child& c, Rusage* out) {
  std::memset(out, 0, sizeof *out);
  FILETIME created, gone, kernel, user;
  if (!c.process || !GetProcessTimes(c.process, &created, &gone, &kernel, &user)) return;
  const auto micros = [](const FILETIME& t) { return int64_t(uint64_t(t.dwHighDateTime) << 32 | t.dwLowDateTime) / 10; };
  out->user_sec = micros(user) / 1000000, out->user_usec = micros(user) % 1000000;
  out->system_sec = micros(kernel) / 1000000, out->system_usec = micros(kernel) % 1000000;
}

// The first child of those `which` picks that has ended, taken off the list unless WNOWAIT: null with 0 when
// there is none yet (WNOHANG), else with ECHILD or EINTR.
std::shared_ptr<Child> wait_child(const std::function<bool(const Child&)>& which, unsigned options, int& error) {
  std::shared_ptr<Child> found;
  error = 0;
  const auto look = [&](int milliseconds) -> int {
    std::unique_lock<std::mutex> guard(g_lock);
    for (int pass = 0; pass < 2; ++pass) {
      bool any = false;
      for (const auto& [pid, c] : children()) {
        if (!which(*c)) continue;
        any = true;
        if (!c->ended || !(options & kExited)) continue;
        found = c;
        if (!(options & kNoWait)) children().erase(pid);
        return 1;
      }
      if (!any) return error = kECHILD, 1;
      if (pass == 0 && (!milliseconds || g_changed.wait_for(guard, std::chrono::milliseconds(milliseconds)) == std::cv_status::timeout)) return 0;
    }
    return 0;
  };
  const auto quiet_look = [&](int milliseconds) {
    SignalsDeferred deferred;
    return look(std::min(milliseconds, 10));  // a signal comes between two looks
  };
  if (wait_with_mask(nullptr, options & kNoHang ? 0 : -1, quiet_look) < 0) error = kEINTR;
  return found;
}

int AA_SYSV bi_wait4(int pid, int* status, int options, Rusage* usage) {
  if (unsigned(options) & ~(kNoHang | kStopped | kContinued | kCloneOptions)) return fail(kEINVAL);
  if (pid == INT32_MIN) return fail(kESRCH);
  int error;
  const auto child = wait_child(
      [&](const Child& c) { return pid == -1 || (pid > 0 ? c.pid == pid : c.group == (pid ? -pid : int(GetCurrentProcessId()))); },
      unsigned(options) | kExited, error);
  if (!child) return error ? fail(error) : 0;
  if (status) *status = child->code == kCldExited ? child->status << 8 : child->status;
  if (usage) usage_of(*child, usage);
  return child->pid;
}
int AA_SYSV bi_waitpid(int pid, int* status, int options) { return bi_wait4(pid, status, options, nullptr); }
int AA_SYSV bi_wait(int* status) { return bi_wait4(-1, status, 0, nullptr); }

struct ChildInfo {  // siginfo_t of SIGCHLD
  int32_t signo, error, code, pad, pid;
  uint32_t uid;
  int32_t status, pad2;
  int64_t user, system;
  uint8_t rest[80];
};
static_assert(sizeof(ChildInfo) == 128);
int AA_SYSV bi_waitid(int type, int id, ChildInfo* info, int options) {
  const unsigned o = unsigned(options);
  if (o & ~(kNoHang | kNoWait | kExited | kStopped | kContinued | kCloneOptions) || !(o & (kExited | kStopped | kContinued))) {
    return fail(kEINVAL);
  }
  enum { kAll, kPid, kGroup, kPidFd };
  if (type < kAll || type > kPidFd || (type == kPid && id <= 0) || (type != kAll && id < 0)) return fail(kEINVAL);
  if (type == kPidFd) {
    id = process_of_pidfd(id);
    if (id < 0) return fail(kEBADF);
  }
  int error;
  const auto child = wait_child(
      [&](const Child& c) {
        return type == kAll || (type == kGroup ? c.group == (id ? id : int(GetCurrentProcessId())) : c.pid == id);
      },
      o, error);
  if (!child && error) return fail(error);
  if (!info) return 0;
  std::memset(info, 0, 24);
  info->status = 0;
  if (child) {
    info->signo = kSigChld;
    info->code = child->code;
    info->pid = child->pid;
    info->uid = uint32_t(process().uid);
    info->status = child->status;
  }
  return 0;
}

}  // namespace

// A Windows process cannot become another program: this one gives the new one its streams, waits for it, ends as
// it did, and takes it along if it is ended before (a job).
int replace_program(const std::string& path, char* const* argv, char* const* environment) {
  if (!process().is_program || !process().start_program) return kENOSYS;
  Stream streams[3];
  for (int i = 0; i < 3; ++i) open_stream(streams[i], i, i);
  int error = 0;
  const HANDLE child = run(path, absolute("."), argv, environment, streams, error);
  if (!child) return error;
  JOBOBJECT_EXTENDED_LIMIT_INFORMATION limits{};
  limits.BasicLimitInformation.LimitFlags = JOB_OBJECT_LIMIT_KILL_ON_JOB_CLOSE | JOB_OBJECT_LIMIT_BREAKAWAY_OK;
  const HANDLE job = CreateJobObjectW(nullptr, nullptr);
  if (job && SetInformationJobObject(job, JobObjectExtendedLimitInformation, &limits, sizeof limits)) AssignProcessToJobObject(job, child);
  set_signal_mask(~uint64_t(0));
  WaitForSingleObject(child, INFINITE);
  DWORD code = 0;
  GetExitCodeProcess(child, &code);
  TerminateProcess(GetCurrentProcess(), code);
  std::abort();
}

int wait_for_child(int pid, int* status) { return bi_waitpid(pid, status, 0); }

bool when_child_ends(int pid, std::function<void()> f) {
  SignalsDeferred deferred;
  {
    std::lock_guard<std::mutex> guard(g_lock);
    const auto it = children().find(pid);
    if (it == children().end()) return false;
    if (!it->second->ended) {
      it->second->when_ended.push_back(std::move(f));
      return true;
    }
  }
  f();
  return true;
}

// A signal for a child ends it, but for those ignored by default: it is another process, whose handlers
// are out of reach.
bool signal_child(int pid, int sig) {
  SignalsDeferred deferred;
  std::lock_guard<std::mutex> guard(g_lock);
  const auto it = children().find(pid);
  if (it == children().end()) return false;
  if (sig > 0 && !it->second->ended && !signal_ignored_by_default(sig)) {
    TerminateProcess(it->second->process, kKilledBySignal | UINT(sig));
  }
  return true;
}

void add_children(Table& t) {
  t["posix_spawn"] = addr(&bi_posix_spawn);
  t["posix_spawnp"] = addr(&bi_posix_spawnp);
  t["system"] = addr(&bi_system);
  t["wait"] = addr(&bi_wait);
  t["waitpid"] = addr(&bi_waitpid);
  t["wait4"] = addr(&bi_wait4);
  t["waitid"] = addr(&bi_waitid);
  t["posix_spawnattr_init"] = addr(&bi_attr_init);
  t["posix_spawnattr_destroy"] = addr(&bi_attr_destroy);
  t["posix_spawnattr_setflags"] = addr(&bi_attr_setflags);
  t["posix_spawnattr_getflags"] = addr(&bi_attr_get<&Attributes::flags, int16_t>);
  t["posix_spawnattr_setpgroup"] = addr(&bi_attr_set<&Attributes::group, int>);
  t["posix_spawnattr_getpgroup"] = addr(&bi_attr_get<&Attributes::group, int>);
  t["posix_spawnattr_setschedparam"] = addr(&bi_attr_set_from<&Attributes::priority, int>);
  t["posix_spawnattr_getschedparam"] = addr(&bi_attr_get<&Attributes::priority, int>);
  t["posix_spawnattr_setschedpolicy"] = addr(&bi_attr_set<&Attributes::policy, int>);
  t["posix_spawnattr_getschedpolicy"] = addr(&bi_attr_get<&Attributes::policy, int>);
  t["posix_spawnattr_setsigmask"] = t["posix_spawnattr_setsigmask64"] = addr(&bi_attr_set_from<&Attributes::mask, uint64_t>);
  t["posix_spawnattr_getsigmask"] = t["posix_spawnattr_getsigmask64"] = addr(&bi_attr_get<&Attributes::mask, uint64_t>);
  t["posix_spawnattr_setsigdefault"] = t["posix_spawnattr_setsigdefault64"] =
      addr(&bi_attr_set_from<&Attributes::defaults, uint64_t>);
  t["posix_spawnattr_getsigdefault"] = t["posix_spawnattr_getsigdefault64"] =
      addr(&bi_attr_get<&Attributes::defaults, uint64_t>);
  t["posix_spawn_file_actions_init"] = addr(&bi_actions_init);
  t["posix_spawn_file_actions_destroy"] = addr(&bi_actions_destroy);
  t["posix_spawn_file_actions_addopen"] = addr(&bi_actions_addopen);
  t["posix_spawn_file_actions_addclose"] = addr(&bi_actions_addclose);
  t["posix_spawn_file_actions_adddup2"] = addr(&bi_actions_adddup2);
  t["posix_spawn_file_actions_addchdir_np"] = addr(&bi_actions_addchdir);
  t["posix_spawn_file_actions_addfchdir_np"] = addr(&bi_actions_addfchdir);
}

}  // namespace aa::bionic
