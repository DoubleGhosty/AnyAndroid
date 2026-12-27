// Small libcore natives of java.io and java.lang (libcore/ojluni/src/main/native,
// android-17.0.0_r1): the conversions of object serialization
// (ObjectInputStream.c, ObjectOutputStream.c, ObjectStreamClass.c) and
// UNIXProcess (UNIXProcess_md.c), which starts the application's own executables as host
// processes (anyandroid elf-exec) and refuses every other program.
#include <windows.h>

#include <algorithm>
#include <atomic>
#include <chrono>
#include <condition_variable>
#include <cstdint>
#include <cstring>
#include <map>
#include <memory>
#include <mutex>
#include <optional>
#include <span>
#include <string>
#include <vector>

#include "common/log.h"
#include "common/text.h"
#include "framework-bridge/internal.h"
#include "vfs/vfs.h"

namespace aa::bridge {

namespace {

using rt::Handle;
using rt::kNull;
using rt::NativeArgs;
using rt::Runtime;
using S = rt::ApiStatus;

// The elements [pos, pos + count) of a primitive array of `width`-byte
// elements. The C natives trust their Java callers; out-of-range indices
// throw here instead of corrupting memory.
uint8_t* elements(Runtime& rt, Handle array, int32_t pos, int32_t count, size_t width) {
  rt::ArrayObject& arr = rt.array(array, "array");
  if (pos < 0 || count < 0 || int64_t(pos) + count > int64_t(arr.length)) {
    rt.throw_new("Ljava/lang/ArrayIndexOutOfBoundsException;",
                 "length=" + std::to_string(arr.length) + "; index=" + std::to_string(int64_t(pos) + count));
  }
  return arr.data.data() + size_t(pos) * width;
}

// bytesToFloats / bytesToDoubles: big-endian bytes to IEEE values, bit for bit.
template <typename Bits>
uint64_t bytes_to_values(Runtime& rt, NativeArgs& a) {
  constexpr size_t kWidth = sizeof(Bits);
  int32_t count = a.i32(4);
  if (count == 0) return 0;
  if (a.h(0) == kNull || a.h(2) == kNull) rt.throw_npe({});
  const uint8_t* src = elements(rt, a.h(0), a.i32(1), int32_t(count * kWidth), 1);
  uint8_t* dst = elements(rt, a.h(2), a.i32(3), count, kWidth);
  for (int32_t i = 0; i < count; ++i) {
    Bits v = 0;
    for (size_t b = 0; b < kWidth; ++b) v = Bits(v << 8) | src[size_t(i) * kWidth + b];
    std::memcpy(dst + size_t(i) * kWidth, &v, kWidth);
  }
  return 0;
}

// floatsToBytes / doublesToBytes: Float.floatToIntBits and
// Double.doubleToLongBits (NaNs collapsed to the canonical NaN), big-endian.
template <typename Bits>
uint64_t values_to_bytes(Runtime& rt, NativeArgs& a) {
  constexpr size_t kWidth = sizeof(Bits);
  constexpr Bits kCanonicalNaN = kWidth == 4 ? Bits(0x7fc00000) : Bits(0x7ff8000000000000ull);
  constexpr Bits kExponent = kWidth == 4 ? Bits(0x7f800000) : Bits(0x7ff0000000000000ull);
  constexpr Bits kMantissa = kWidth == 4 ? Bits(0x007fffff) : Bits(0x000fffffffffffffull);
  int32_t count = a.i32(4);
  if (count == 0) return 0;
  if (a.h(0) == kNull || a.h(2) == kNull) rt.throw_npe({});
  const uint8_t* src = elements(rt, a.h(0), a.i32(1), count, kWidth);
  uint8_t* dst = elements(rt, a.h(2), a.i32(3), int32_t(count * kWidth), 1);
  for (int32_t i = 0; i < count; ++i) {
    Bits v;
    std::memcpy(&v, src + size_t(i) * kWidth, kWidth);
    if ((v & kExponent) == kExponent && (v & kMantissa) != 0) v = kCanonicalNaN;
    for (size_t b = 0; b < kWidth; ++b) dst[size_t(i) * kWidth + b] = uint8_t(v >> (8 * (kWidth - 1 - b)));
  }
  return 0;
}

// --- UNIXProcess ---------------------------------------------------------------------------------
// forkAndExec runs an executable of the application (an ELF PIE of x86_64, or of AArch64 with the
// translator: what an application ships in its lib directory, such as a GTP engine) as a child
// process of the host, `anyandroid elf-exec`, which sees the same file system; its standard
// streams are Windows pipes, relayed to pipes of this process (install_host_pipe). Every other
// program (the system's /system/bin tools, a name searched in PATH, scripts) stays refused with
// EACCES, as the application's SELinux domain refuses most of them.

constexpr int32_t kENOENT = 2, kEACCES = 13, kENOEXEC = 8;

struct Child {
  HANDLE process = nullptr;
  // The relays of the child's output and error still running: its last bytes reach their
  // pipes before waitForProcessExit returns, as a kernel pipe holds them at exit.
  std::shared_ptr<std::atomic<int>> outputs;
};

struct Children {
  std::mutex lock;
  std::condition_variable relayed;
  std::map<int32_t, Child> by_pid;
};

Children& children() {
  static auto* c = new Children();  // the process's life (relay threads may outlive main)
  return *c;
}

[[noreturn]] void throw_exec_error(Runtime& rt, int32_t err) {
  // throwIOException of UNIXProcess_md.c: "error=<errno>, <strerror>".
  rt::Handle e = construct(rt, "Ljava/io/IOException;", "(Ljava/lang/String;)V",
                           {rt.new_string_utf8("error=" + std::to_string(err) + ", " + strerror_text(err))});
  throw rt::JavaThrow{e};
}

// The NUL-separated strings of a byte[] (prog, argBlock, envBlock, dir), at most `count` (-1: all).
std::vector<std::string> c_strings(Runtime& rt, Handle array, int32_t count) {
  std::vector<std::string> out;
  if (array == kNull) return out;
  rt::ArrayObject& arr = rt.array(array, "byte[]");
  std::string cur;
  for (uint32_t i = 0; i < arr.length && (count < 0 || int32_t(out.size()) < count); ++i) {
    char c = char(arr.data[i]);
    if (c == 0) {
      out.push_back(std::move(cur));
      cur.clear();
    } else {
      cur += c;
    }
  }
  if (!cur.empty() && (count < 0 || int32_t(out.size()) < count)) out.push_back(std::move(cur));
  return out;
}

// A command-line argument quoted as CommandLineToArgvW reads it.
std::wstring quote(const std::wstring& arg) {
  if (!arg.empty() && arg.find_first_of(L" \t\"") == std::wstring::npos) return arg;
  std::wstring out = L"\"";
  size_t backslashes = 0;
  for (wchar_t c : arg) {
    if (c == L'\\') {
      ++backslashes;
      continue;
    }
    out.append(c == L'"' ? backslashes * 2 + 1 : backslashes, L'\\');
    backslashes = 0;
    out += c;
  }
  out.append(backslashes * 2, L'\\');
  return out + L"\"";
}

// Strings as hexadecimal digits, each followed by its NUL (elf-exec's --argv-hex, --env-hex).
std::string hex_of(const std::vector<std::string>& strings) {
  static const char* digits = "0123456789abcdef";
  std::string out;
  for (const std::string& s : strings) {
    for (unsigned char c : s) {
      out += digits[c >> 4];
      out += digits[c & 15];
    }
    out += "00";
  }
  return out;
}

// Whether the file at `path` (resolved, in the VFS) is an executable elf-exec runs: ELF64 little
// endian, ET_DYN with a PT_INTERP (a PIE executable; a shared library has none), an entry point,
// x86_64 or, with the translator, AArch64. 0, else the errno execve gives.
int32_t check_executable(vfs::Vfs& v, const std::string& path) {
  vfs::VStat st;
  try {
    st = v.stat(path);
  } catch (const vfs::VfsError& e) {
    return e.err;
  }
  if (st.type != vfs::NodeType::kFile) return kEACCES;
  std::vector<uint8_t> head(4096);
  try {
    int32_t fd = v.open(path, vfs::kO_RDONLY, 0);
    size_t got = 0;
    try {
      got = v.pread(fd, head, 0);
    } catch (...) {
      v.close(fd);
      throw;
    }
    v.close(fd);
    head.resize(got);
  } catch (const vfs::VfsError& e) {
    return e.err;
  }
  auto u16 = [&](size_t at) { return uint16_t(head[at] | head[at + 1] << 8); };
  auto u32 = [&](size_t at) { return uint32_t(u16(at) | uint32_t(u16(at + 2)) << 16); };
  auto u64 = [&](size_t at) { return uint64_t(u32(at)) | uint64_t(u32(at + 4)) << 32; };
  if (head.size() < 64 || std::memcmp(head.data(), "\x7f" "ELF", 4) != 0) return kENOEXEC;
  if (head[4] != 2 || head[5] != 1 || u16(16) != 3 /* ET_DYN */ || u64(24) == 0) return kENOEXEC;
  uint16_t machine = u16(18);
#ifdef AA_HAVE_ARM64
  bool runnable = machine == 62 /* EM_X86_64 */ || machine == 183 /* EM_AARCH64 */;
#else
  bool runnable = machine == 62;
#endif
  if (!runnable) return kENOEXEC;
  uint64_t phoff = u64(32);
  uint16_t phentsize = u16(54), phnum = u16(56);
  for (uint16_t i = 0; i < phnum; ++i) {
    uint64_t at = phoff + uint64_t(i) * phentsize;
    if (phentsize < 56 || at + 4 > head.size()) break;
    if (u32(size_t(at)) == 3 /* PT_INTERP */) return 0;
  }
  return kENOEXEC;
}

// A Windows handle the child inherits for one of its standard streams: a pipe (fds[i] == -1),
// this process's own stream (0-2, ProcessBuilder.Redirect.INHERIT), a file's handle (a
// redirection to a file), else the NUL device.
struct StdHandle {
  HANDLE child = nullptr;   // inheritable, closed here once the child is started
  HANDLE parent = nullptr;  // our end of the pipe (fds[i] == -1)
};

HANDLE inheritable(HANDLE h) {
  HANDLE dup = nullptr;
  if (!h || h == INVALID_HANDLE_VALUE ||
      !DuplicateHandle(GetCurrentProcess(), h, GetCurrentProcess(), &dup, 0, TRUE, DUPLICATE_SAME_ACCESS)) {
    return nullptr;
  }
  return dup;
}

HANDLE null_device(bool write) {
  SECURITY_ATTRIBUTES sa{sizeof(sa), nullptr, TRUE};
  return CreateFileW(L"NUL", write ? GENERIC_WRITE : GENERIC_READ, FILE_SHARE_READ | FILE_SHARE_WRITE, &sa,
                     OPEN_EXISTING, 0, nullptr);
}

std::optional<StdHandle> std_handle(int i, int32_t fd) {
  StdHandle h;
  bool child_reads = i == 0;
  if (fd == -1) {
    HANDLE r = nullptr, w = nullptr;
    if (!CreatePipe(&r, &w, nullptr, 1 << 16)) return std::nullopt;
    h.child = child_reads ? r : w;
    h.parent = child_reads ? w : r;
    SetHandleInformation(h.child, HANDLE_FLAG_INHERIT, HANDLE_FLAG_INHERIT);
    return h;
  }
  if (fd >= 0 && fd <= 2) {
    h.child = inheritable(GetStdHandle(fd == 0 ? STD_INPUT_HANDLE : fd == 1 ? STD_OUTPUT_HANDLE : STD_ERROR_HANDLE));
  } else if (libcore_vfs().is_open(fd)) {
    if (void* file = libcore_vfs().open_file(fd)->host_handle()) h.child = inheritable(file);
  }
  if (!h.child) h.child = null_device(!child_reads);
  return h;
}

// The Windows process that runs `p` (elf-exec), with its streams; else null and execve's errno.
HANDLE start_elf(const bionic::Program& p, int& error) {
  const LibcoreConfig& cfg = libcore_config();
  error = kEACCES;
  if (cfg.child_executable.empty()) return nullptr;
  vfs::Vfs& v = libcore_vfs();
  std::string path;
  try {
    path = v.resolve(p.path);
  } catch (const vfs::VfsError& e) {
    error = e.err;
    return nullptr;
  }
  for (const char* system : {"/system/", "/apex/", "/vendor/", "/product/", "/system_ext/", "/odm/"}) {
    if (path.rfind(system, 0) == 0) return nullptr;
  }
  if ((error = check_executable(v, path)) != 0) return nullptr;

  std::wstring cmd = quote(cfg.child_executable) + L" elf-exec";
  for (size_t i = 0; i < cfg.child_options.size(); ++i) {
    if (cfg.child_options[i] == "--log-level" && i + 1 < cfg.child_options.size()) {  // keep stderr the program's
      ++i;
      continue;
    }
    cmd += L" " + quote(text::to_wide(cfg.child_options[i]));
  }
  if (!cfg.child_apk.empty()) cmd += L" --apk " + quote(text::to_wide(cfg.child_apk));
  cmd += L" --uid " + std::to_wstring(cfg.uid);
  cmd += L" --argv-hex " + text::to_wide(hex_of(p.arguments));
  if (!p.environment.empty()) cmd += L" --env-hex " + text::to_wide(hex_of(p.environment));
  if (!p.directory.empty()) cmd += L" --dir " + text::to_wide(hex_of({p.directory}));
  cmd += L" " + quote(text::to_wide(path));

  // Only its streams are inherited, not every inheritable handle of this process.
  HANDLE streams[3];
  std::vector<HANDLE> unique, made;
  for (int i = 0; i < 3; ++i) {
    streams[i] = p.streams[i];
    if (!streams[i]) made.push_back(streams[i] = null_device(i > 0));
    if (std::find(unique.begin(), unique.end(), streams[i]) == unique.end()) unique.push_back(streams[i]);
  }
  SIZE_T attr_size = 0;
  InitializeProcThreadAttributeList(nullptr, 1, 0, &attr_size);
  std::vector<uint8_t> attr_buf(attr_size);
  auto* attrs = reinterpret_cast<LPPROC_THREAD_ATTRIBUTE_LIST>(attr_buf.data());
  STARTUPINFOEXW si{};
  si.StartupInfo.cb = sizeof(si);
  si.StartupInfo.dwFlags = STARTF_USESTDHANDLES;
  si.StartupInfo.hStdInput = streams[0];
  si.StartupInfo.hStdOutput = streams[1];
  si.StartupInfo.hStdError = streams[2];
  const bool attrs_ok = InitializeProcThreadAttributeList(attrs, 1, 0, &attr_size) &&
                        UpdateProcThreadAttribute(attrs, 0, PROC_THREAD_ATTRIBUTE_HANDLE_LIST, unique.data(),
                                                  unique.size() * sizeof(HANDLE), nullptr, nullptr);
  if (attrs_ok) si.lpAttributeList = attrs;
  std::vector<wchar_t> line(cmd.begin(), cmd.end());
  line.push_back(0);
  PROCESS_INFORMATION pi{};
  const BOOL started = CreateProcessW(cfg.child_executable.c_str(), line.data(), nullptr, nullptr, TRUE,
                                      CREATE_NO_WINDOW | (attrs_ok ? EXTENDED_STARTUPINFO_PRESENT : 0), nullptr, nullptr,
                                      &si.StartupInfo, &pi);
  const DWORD failure = GetLastError();
  if (attrs_ok) DeleteProcThreadAttributeList(attrs);
  for (HANDLE h : made) CloseHandle(h);
  if (!started) {
    log::warn("process", "elf-exec : CreateProcess : erreur " + std::to_string(failure));
    error = kEACCES;
    return nullptr;
  }
  CloseHandle(pi.hThread);
  log::info("process", "exécutable " + path + " démarré (pid " + std::to_string(pi.dwProcessId) + ")");
  return pi.hProcess;
}

int32_t fork_and_exec(Runtime& rt, NativeArgs& a) {
  std::vector<std::string> prog = c_strings(rt, a.h(1), 1);  // 0: this
  if (prog.empty() || prog[0].empty()) throw_exec_error(rt, kENOENT);
  std::vector<std::string> argv = {prog[0]};
  for (std::string& s : c_strings(rt, a.h(2), a.i32(3))) argv.push_back(std::move(s));
  std::vector<std::string> envp;
  bool inherit_env = a.h(4) == kNull;
  if (!inherit_env) envp = c_strings(rt, a.h(4), a.i32(5));
  std::vector<std::string> dir = c_strings(rt, a.h(6), 1);
  if (a.h(7) == kNull) rt.throw_npe({});
  rt::ArrayObject& fds_array = rt.array(a.h(7), "int[]");
  if (fds_array.length < 3) rt.throw_new("Ljava/lang/ArrayIndexOutOfBoundsException;", "fds");
  int32_t fds[3];
  std::memcpy(fds, fds_array.data.data(), sizeof fds);
  bool redirect_error = a.z(8);

  // A name without '/' is searched in PATH (execvpe): the system's directories, refused.
  if (prog[0].find('/') == std::string::npos) throw_exec_error(rt, kEACCES);
  if (inherit_env) {
    for (const auto& [k, val] : process_environment()) envp.push_back(k + "=" + val);
  }
  bionic::Program program;
  program.path = vfs::Vfs::normalize(prog[0], dir.empty() || dir[0].empty() ? "/" : dir[0]);
  program.arguments = std::move(argv);
  program.environment = std::move(envp);
  if (!dir.empty()) program.directory = dir[0];

  StdHandle std_handles[3];
  auto close_all = [&] {
    for (StdHandle& h : std_handles) {
      if (h.child) CloseHandle(h.child);
      if (h.parent) CloseHandle(h.parent);
      h = StdHandle{};
    }
  };
  for (int i = 0; i < 3; ++i) {
    int32_t fd = i == 2 && redirect_error ? -1 : fds[i];
    std::optional<StdHandle> h = std_handle(i, fd);
    if (!h) {
      close_all();
      throw_exec_error(rt, 24);  // EMFILE
    }
    std_handles[i] = *h;
  }
  HANDLE child_err = std_handles[2].child;
  if (redirect_error) {
    // The child's error is its output; the error pipe asked for reads EOF at once, as the
    // C code's, whose child closes its end.
    CloseHandle(std_handles[2].child);
    std_handles[2].child = nullptr;
    child_err = std_handles[1].child;
  }
  program.streams[0] = std_handles[0].child;
  program.streams[1] = std_handles[1].child;
  program.streams[2] = child_err;
  int error = 0;
  const HANDLE process = start_elf(program, error);
  for (StdHandle& h : std_handles) {
    if (h.child) CloseHandle(h.child);
    h.child = nullptr;
  }
  if (!process) {
    close_all();
    throw_exec_error(rt, error);
  }
  const int32_t pid = int32_t(GetProcessId(process));
  auto outputs = std::make_shared<std::atomic<int>>(0);
  {
    std::lock_guard<std::mutex> guard(children().lock);
    children().by_pid[pid] = Child{process, outputs};
  }
  // Our ends as descriptors, returned in fds (-1 where the stream was not a pipe).
  for (int i = 0; i < 3; ++i) {
    int32_t out_fd = -1;
    if (HANDLE h = std_handles[i].parent) {
      std_handles[i].parent = nullptr;
      std::function<void()> on_end;
      if (i > 0) {
        ++*outputs;
        on_end = [outputs] {
          std::lock_guard<std::mutex> guard(children().lock);
          --*outputs;
          children().relayed.notify_all();
        };
      }
      if (int32_t err = install_host_pipe(h, i > 0, std::move(on_end), out_fd)) {
        if (i > 0) --*outputs;
        log::warn("process", "elf-exec : tube " + std::to_string(i) + " : errno " + std::to_string(err));
        out_fd = -1;
      }
    }
    std::memcpy(fds_array.data.data() + size_t(i) * 4, &out_fd, 4);
  }
  return pid;
}

// waitForProcessExit: the child's exit status as UNIXProcess_md.c reports it (WEXITSTATUS, or
// 0x80 + the signal: destroyProcess's SIGKILL is 137), waited for without the GIL.
int32_t wait_for_exit(Runtime& rt, int32_t pid) {
  Child c;
  {
    std::lock_guard<std::mutex> guard(children().lock);
    auto it = children().by_pid.find(pid);
    if (it == children().by_pid.end()) return -1;
    c = it->second;
  }
  DWORD code = DWORD(-1);
  rt.run_blocking([&] {
    while (WaitForSingleObject(c.process, 100) == WAIT_TIMEOUT) {
      if (rt.shutting_down()) return;
    }
    GetExitCodeProcess(c.process, &code);
    // The output's last bytes relayed (bounded: a grandchild could keep the pipe open).
    std::unique_lock<std::mutex> lk(children().lock);
    children().relayed.wait_for(lk, std::chrono::seconds(5), [&] { return c.outputs->load() == 0; });
  });
  {
    std::lock_guard<std::mutex> guard(children().lock);
    children().by_pid.erase(pid);
  }
  CloseHandle(c.process);
  return int32_t(code & 0xff);
}

}  // namespace

void attach_device(bionic::Process& p) {
  p.uid = libcore_config().uid;
  p.internet = libcore_config().internet;
  p.property = [](const std::string& key) { return system_property(key); };
  p.property_names = [] { return system_property_names(); };
  p.interfaces = [] { return native_interfaces(); };
  p.start_program = &start_elf;
}

void register_libcore_lang(rt::NativeRegistry& r) {
  const char* in = "Ljava/io/ObjectInputStream;";
  r.bind(in, "bytesToFloats", "([BI[FII)V", bytes_to_values<uint32_t>);
  r.bind(in, "bytesToDoubles", "([BI[DII)V", bytes_to_values<uint64_t>);
  const char* out = "Ljava/io/ObjectOutputStream;";
  r.bind(out, "floatsToBytes", "([FI[BII)V", values_to_bytes<uint32_t>);
  r.bind(out, "doublesToBytes", "([DI[BII)V", values_to_bytes<uint64_t>);

  // ObjectStreamClass.hasStaticInitializer: JNI's GetStaticMethodID finds the
  // first <clinit> up the superclass chain (initializing the class); without
  // inheritStaticInitializer, one inherited from a superclass does not count.
  r.bind("Ljava/io/ObjectStreamClass;", "hasStaticInitializer", "(Ljava/lang/Class;Z)Z",
         [](Runtime& rt, NativeArgs& a) -> uint64_t {
           rt::Class* c = rt.mirror_class(a.h(0));
           if (!c) rt.throw_npe({});
           rt.ensure_initialized(c);
           auto first_clinit = [](rt::Class* k) -> rt::Method* {
             for (; k; k = k->super) {
               if (rt::Method* m = k->declared_method("<clinit>", "()V")) return m;
             }
             return nullptr;
           };
           rt::Method* clinit = first_clinit(c);
           if (!clinit) return rt::ret_bool(false);
           if (a.z(1) || !c->super) return rt::ret_bool(true);
           return rt::ret_bool(clinit != first_clinit(c->super));
         });

  // UNIXProcess_md.c: the application's own executables run as host processes (elf-exec);
  // anything else fails as exec(2) refusing the program, with throwIOException's message
  // ("error=13, Permission denied").
  const char* up = "Ljava/lang/UNIXProcess;";
  r.bind(up, "initIDs", "()V", [](Runtime&, NativeArgs&) -> uint64_t { return 0; });
  r.bind(up, "forkAndExec", "([B[BI[BI[B[IZ)I", [](Runtime& rt, NativeArgs& a) -> uint64_t {
    return rt::ret_int(fork_and_exec(rt, a));
  }, S::kPartial, "exécutables ELF de l'application (elf-exec) ; autres programmes refusés (EACCES)");
  r.bind(up, "waitForProcessExit", "(I)I", [](Runtime& rt, NativeArgs& a) -> uint64_t {
    return rt::ret_int(wait_for_exit(rt, a.i32(1)));  // 0: this
  });
  // destroyProcess (static): SIGKILL, whose wait status waitForProcessExit reports as 0x80 + 9.
  r.bind(up, "destroyProcess", "(I)V", [](Runtime&, NativeArgs& a) -> uint64_t {
    std::lock_guard<std::mutex> guard(children().lock);
    auto it = children().by_pid.find(a.i32(0));
    if (it != children().by_pid.end()) TerminateProcess(it->second.process, bionic::kKilledBySignal | 9);
    return 0;
  });
}

}  // namespace aa::bridge
