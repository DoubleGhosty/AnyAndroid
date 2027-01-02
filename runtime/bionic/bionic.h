#pragma once

// The bionic shims (G4-J5, ADR-009): the libc, libm, libdl and liblog entry points an Android
// x86_64 shared object imports, as System V AMD64 functions (AA_SYSV) over AnyAndroid's own
// services instead of Linux system calls:
//  - files go through the process's virtual file system (ADR-005), so a descriptor a .so opens is
//    the same one the libcore sees, with Linux errno values;
//  - liblog writes to a sink (logcat format by default), libdl to the ELF Linker;
//  - types that differ between bionic's LP64 ABI and Windows' LLP64 (long, off_t, struct stat,
//    struct timespec, va_list, long double) are converted at the boundary.
// Constants and messages follow bionic and liblog at android-17.0.0_r1 (pthread.h, dlfcn.h,
// sys/stat.h, private/bionic_fortify.h, liblog/logger_write.cpp).
//
// What is not here yet: ELF TLS and %fs (stack protector, G4-J8), threads (pthread_create),
// signals, sockets, mmap, locale, wide characters, scanf. An import the shims do not provide
// stays unresolved and the load fails as bionic reports it ("cannot locate symbol").

#include <cstddef>
#include <cstdint>
#include <functional>
#include <memory>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace aa::vfs {
class Vfs;
struct MappedPart;
}
namespace aa::elf {
class Linker;
struct LibraryFile;
}

namespace aa::bionic {

// A network interface as getifaddrs reports it: name, index (from 1, as the kernel numbers them),
// IFF_* flags, and its addresses as Linux sockaddr bytes (AF_INET 2 or AF_INET6 10 first,
// sockaddr_in or sockaddr_in6 after), each with its netmask and, for IPv4, its broadcast.
struct NetInterface {
  struct Address {
    std::vector<uint8_t> addr, netmask, broadcast;  // broadcast empty when none
  };
  std::string name;
  int index = 0;
  uint32_t flags = 0;
  std::vector<Address> addresses;
};

// A Bitmap's pixels as libjnigraphics describes them (AndroidBitmapInfo).
struct BitmapPixels {
  uint32_t width = 0, height = 0, stride = 0;
  int32_t format = 0;  // ANDROID_BITMAP_FORMAT_*
  uint32_t flags = 0;  // ANDROID_BITMAP_FLAGS_*
  void* pixels = nullptr;
  int32_t data_space = 0;  // ADATASPACE_*
  bool valid = true;       // false for a recycled Bitmap, which is still described
};

// An image file being decoded for native code (AImageDecoder, android/imagedecoder.h). Each function
// has the checks and the result (`Result`) of the NDK function it is behind, but for null arguments.
// Not thread-safe, as Android's.
class ImageDecoder {
 public:
  struct Result {  // ANDROID_IMAGE_DECODER_*
    enum : int {
      kSuccess = 0,
      kIncomplete = -1,
      kError = -2,
      kInvalidConversion = -3,
      kInvalidScale = -4,
      kBadParameter = -5,
      kInvalidInput = -6,
      kSeekError = -7,
      kInternalError = -8,
      kUnsupportedFormat = -9,
      kFinished = -10,
      kInvalidState = -11,
    };
  };
  struct Frame {  // AImageDecoderFrameInfo
    int32_t duration_ms = 0;
    int32_t left = 0, top = 0, right = 0, bottom = 0;
    int32_t dispose = 1, blend = 2;  // ANDROID_IMAGE_DECODER_DISPOSE_OP_NONE, ..._BLEND_OP_SRC_OVER
    bool alpha_within_bounds = false;
  };

  virtual ~ImageDecoder() = default;
  // The header.
  virtual int32_t width() const = 0;
  virtual int32_t height() const = 0;
  virtual const char* mime() const = 0;
  virtual int32_t data_space() const = 0;
  virtual int32_t format() const = 0;       // ANDROID_BITMAP_FORMAT_*
  virtual int32_t alpha_flags() const = 0;  // ANDROID_BITMAP_FLAGS_ALPHA_*
  virtual void sampled_size(int32_t sample, int32_t& width, int32_t& height) const = 0;
  // What the pixels are to be.
  virtual int set_format(int32_t format) = 0;
  virtual int set_data_space(int32_t data_space) = 0;
  virtual int set_unpremultiplied(bool required) = 0;
  virtual int set_target_size(int32_t width, int32_t height) = 0;
  virtual int set_crop(int32_t left, int32_t top, int32_t right, int32_t bottom) = 0;
  virtual size_t minimum_stride() const = 0;
  // The current image, into `size` bytes at `pixels`; nothing is written past the last pixel.
  virtual int decode(void* pixels, size_t stride, size_t size) = 0;
  // The animation.
  virtual bool animated() = 0;
  virtual int32_t repeat_count() = 0;
  virtual int advance() = 0;
  virtual int rewind() = 0;
  virtual void handle_dispose_previous(bool handle) = 0;
  virtual int frame(Frame& out) = 0;
};

// AF_UNIX sockets, as the libcore makes them (its emulation over loopback sockets, socket nodes
// in the VFS, SCM_RIGHTS within the process), for native code: the same sockets, so that a
// descriptor goes either way between Java and native code. Each returns its result or -errno;
// they wait without the VFS's lock and take it themselves.

struct UnixSockets {
  using In = std::vector<std::pair<const void*, size_t>>;
  using Out = std::vector<std::pair<void*, size_t>>;
  // SOCK_STREAM, SOCK_DGRAM, SOCK_SEQPACKET; flags: SOCK_NONBLOCK. A descriptor.
  std::function<int(int type, int flags)> socket;
  std::function<int(int type, int flags, int fds[2])> socketpair;
  std::function<bool(int fd)> is_unix;
  // The socket's type (SOCK_STREAM, SOCK_DGRAM, SOCK_SEQPACKET).
  std::function<int(int fd)> type;
  // sun_path as given (a leading NUL: the abstract namespace; empty: autobind).
  std::function<int(int fd, const std::string& sun_path)> bind;
  std::function<int(int fd, const std::string& sun_path)> connect;
  std::function<int(int fd, int backlog)> listen;
  std::function<int(int fd, int flags, std::string* peer)> accept;
  std::function<int(int fd, bool peer, std::string* name)> name;
  // Bytes sent with `fds` passed along (SCM_RIGHTS), to `to` (a datagram's destination) if any.
  std::function<int64_t(int fd, const In& data, const std::string* to, const std::vector<int>& fds, int flags)> send;
  // Bytes received; `from` the sender's name, `fds` the descriptors that came (installed),
  // `truncated` a datagram or record cut short. flags: MSG_PEEK, MSG_DONTWAIT.
  std::function<int64_t(int fd, const Out& data, std::string* from, std::vector<int>* fds, bool* truncated, int flags)>
      receive;
};

// A program to run: its file (absolute), its arguments and environment, the directory it starts in and the
// inheritable Windows handles of its standard input, output and error (null: a closed one). `process`: the
// Windows process, once started.
struct Program {
  std::string path;
  std::vector<std::string> arguments, environment;
  std::string directory;
  void* streams[3] = {};
  void* process = nullptr;
};
// The exit code of a process that a signal ended, with the signal: its low byte is 128 + the signal, what a
// shell and UNIXProcess report.
constexpr uint32_t kKilledBySignal = 0x53494780;

// --- Signals and translated code (signals.cpp, runtime/arm64) ------------------------------------------

// While one lives, a signal for this thread waits: Linux too interrupts a system call only where it waits, and
// a handler may call the functions whose lock the thread holds.
class SignalsDeferred {
 public:
  SignalsDeferred();
  ~SignalsDeferred();
  SignalsDeferred(const SignalsDeferred&) = delete;
  SignalsDeferred& operator=(const SignalsDeferred&) = delete;
};

// A fault of AArch64 code: the signal the kernel sends for it (SIGSEGV, SIGBUS, SIGILL, SIGTRAP), si_code, si_addr,
// the instruction, and what the signal frame says of it (ESR_EL1; 0: nothing).
struct Fault {
  int sig = 0;
  int32_t code = 0;
  uint64_t address = 0, pc = 0, syndrome = 0;
};
// SIGSEGV's si_code for `address`: SEGV_ACCERR in a page that exists (PROT_NONE's too), SEGV_MAPERR elsewhere.
int32_t segv_code(uint64_t address);
// The fault's signal on the calling thread: true once its handler has returned, false when there is none
// (or the thread blocks the signal), and the process must end.
bool deliver_fault(const Fault& f);
// That end, with the lines debuggerd logs: the signal, where the code was, `registers` by name.
[[noreturn]] void die_of_fault(const Fault& f, const std::vector<std::pair<const char*, uint64_t>>& registers);

// A handler to run on the calling thread, its mask already in place.
struct HandlerRun {
  uint64_t handler = 0;
  int sig = 0;
  const void* info = nullptr;           // the siginfo_t, 128 bytes
  uint64_t mask = 0;                    // uc_sigmask: the interrupted code's, which the handler may change
  const Fault* fault = nullptr;         // of the translated code; null for a signal that was sent
  uint64_t stack = 0, stack_size = 0;   // sigaltstack's (size 0: none)
  bool on_stack = false;                // SA_ONSTACK: to be run there
};
// What the translator of AArch64 code does for the signals of a thread.
struct GuestSignals {
  // True when the calling thread is in translated code: its signals wait until it calls deliver_signals,
  // which it does at the next stop.
  bool (*running)() = nullptr;
  // Runs a handler that is AArch64 code; false for another.
  bool (*handle)(HandlerRun& run) = nullptr;
  // The stack pointer of the thread's AArch64 code, 0 without any.
  uint64_t (*stack_pointer)() = nullptr;
  // Where the function of the host that this code has called returns to (X30), 0 without any.
  uint64_t (*return_address)() = nullptr;
};
void set_guest_signals(const GuestSignals& guest);
// Delivers the signals pending for the calling thread, unless it is in translated code (running).
void deliver_signals();

// The process the shims serve. Every field is optional: without a VFS, file functions fail with
// ENOENT/EBADF; without a Linker, dlopen fails.
struct Process {
  vfs::Vfs* vfs = nullptr;
  elf::Linker* linker = nullptr;
  // liblog's output (priority 2-7 as android/log.h, tag, message). Default: stderr, logcat format.
  std::function<void(int priority, std::string_view tag, std::string_view message)> log;
  // abort(), FORTIFY and __android_log_assert end here with their message; must not return.
  // Default: the message on stderr, then std::abort().
  std::function<void(const std::string& message)> fatal;
  // Runs `work` (a VFS access) under the lock that guards the VFS for the rest of the process
  // (in a runtime: the GIL, which native code runs without; rt::NativeAccess). Default: a lock of the shims' own,
  // which the threads of the native code take in turn.
  std::function<void(const std::function<void()>& work)> locked;
  // android.permission.INTERNET: without it socket(AF_INET, AF_INET6) fails with EPERM
  // (netdClientSocket) and getaddrinfo with EAI_NODATA, as on Android.
  bool internet = true;
  // The application's uid (getuid, geteuid; getgid as its own group), and the environment the
  // process starts with (environ, getenv): Android's, as the libcore sees it.
  int uid = 10000;
  std::vector<std::pair<std::string, std::string>> environment;
  // The system properties (__system_property_get, _find, _read_callback): the value of a key,
  // none when unset. Default: no property at all.
  std::function<std::optional<std::string>(const std::string& key)> property;
  std::function<std::vector<std::string>()> property_names;  // the keys (__system_property_foreach)
  // The network interfaces (getifaddrs, if_nametoindex, if_indextoname), the same list as the
  // libcore's NetworkInterface. Default: lo alone (127.0.0.1 and ::1).
  std::function<std::vector<NetInterface>()> interfaces;
  // The name servers android_res_nsend asks, as Linux sockaddr bytes. Default: those of Windows' interfaces.
  std::function<std::vector<std::vector<uint8_t>>()> name_servers;
  // libandroid's ALooper on the threads' Java Loopers: the MessageQueue of the calling thread (0
  // when it has none), and `work` run on the thread of a queue from its MessageQueue.nativePollOnce,
  // as Looper::pollOnce runs the callbacks of watched descriptors (without the runtime's lock,
  // as native code runs) once the monotonic clock reaches `due` (nanoseconds; 0: at once); false
  // when that queue no longer exists. Default: no Java Looper.
  std::function<intptr_t()> current_looper;
  std::function<bool(intptr_t queue, int64_t due, std::function<void()> work)> post_to_looper;
  // The display's vsync period in nanoseconds (AChoreographer); vsyncs fall on its multiples.
  int64_t vsync_period = 16666667;
  // AF_UNIX (socket(AF_UNIX), socketpair, SCM_RIGHTS): the libcore's. Default: none
  // (EAFNOSUPPORT, socketpair as a pair of plain loopback sockets).
  UnixSockets unix_sockets;
  // FIFOs (mkfifo): what the VFS keeps of a new one, and its opening (open's flags), which waits for
  // the other end: a descriptor, or -errno. The libcore's, so that a FIFO joins Java and native code.
  // Default: none (a FIFO can be made, not opened: ENXIO).
  std::function<std::string()> new_fifo;
  std::function<int(const std::string& path, int flags)> open_fifo;
  // A program of the application run as a process of its own (posix_spawn): the Windows process, or null with
  // execve's errno in `error`. Default: none (posix_spawn: ENOSYS).
  std::function<void*(const Program&, int& error)> start_program;
  // This process is such a program, which exec may replace (in an application's process: ENOSYS).
  bool is_program = false;
  // libjnigraphics (AndroidBitmap_*): the pixels of an android.graphics.Bitmap given by JNI.
  // `get` fills `out` (false: not a Bitmap of a format given to native code) and, with `lock`,
  // keeps its pixels where they are until `unlock`, which tells the Bitmap they changed.
  // Default: none (ANDROID_BITMAP_RESULT_BAD_PARAMETER).
  std::function<bool(void* env, void* bitmap, bool lock, BitmapPixels* out)> bitmap;
  std::function<bool(void* env, void* bitmap)> unlock_bitmap;
  // AndroidBitmap_compress: `image` encoded as `format` (ANDROID_BITMAP_COMPRESS_FORMAT_*), handed to
  // `write` until it returns false; an ANDROID_BITMAP_RESULT_*. Default: none (..._JNI_EXCEPTION).
  std::function<int(const BitmapPixels& image, int32_t format, int32_t quality,
                    const std::function<bool(const void* data, size_t size)>& write)>
      compress_image;
  // AImageDecoder_createFrom*: a decoder of the file, which is copied; an ImageDecoder::Result.
  // Default: none (ANDROID_IMAGE_DECODER_UNSUPPORTED_FORMAT).
  std::function<int(std::span<const uint8_t> file, std::unique_ptr<ImageDecoder>& out)> image_decoder;
  // The functions of the platform libraries whose code is not here (libEGL, libGLESv2, libandroid's
  // ANativeWindow: the bridge), by name; null for one it does not have. Default: none.
  std::function<void*(std::string_view)> symbols;
};

// The process's name as native code sees it (__progname, getprogname): "app_process64" until
// the runtime names the process (Process.setArgV0, as zygote renames argv[0] for an app).
void set_program_name(std::string_view name);
// The tag of the log lines without one (__android_log_set_default_tag): zygote gives the application's.
void set_default_log_tag(const std::string& tag);
// __android_log_is_loggable: whether a line of `priority` (android/log.h) is logged, from the log.tag properties of
// its tag (empty: the default one), the process's minimum priority, else `default_priority`.
bool log_is_loggable(int priority, std::string_view tag, int default_priority,
                     const std::function<std::optional<std::string>(const std::string&)>& property);

// umask(2): the process's file mode creation mask (077 at start, as zygote leaves it to an
// application), replaced by `mask`; the previous one. Remembered only: the VFS decides its permissions.
uint32_t exchange_umask(uint32_t mask);

// Gives /proc what it shows of this process that bionic knows (vfs/process_view.h): done by attach; before, for a process
// that has run no native code yet, by its host. `environment`: the one the process started with.
void publish_process_view(std::function<std::vector<std::pair<std::string, std::string>>()> environment);

// For /proc/self/maps: what these addresses are now (mmap, a stack of the translator), and that they no longer are (munmap).
void note_mapping(uint64_t begin, uint64_t size, vfs::MappedPart part);
void forget_mapping(uint64_t begin, uint64_t size);

// getauxval's entry for the process's x86_64 code or its AArch64 one, and /proc/self/auxv's; none when absent.
std::optional<uint64_t> auxiliary_value(uint64_t type, bool aarch64);

// The arguments of the program the process runs (a dynamic executable started by the host,
// anyandroid elf-exec): what __libc_init passes to its main, argv[0] first (its basename also
// becomes the program name).
void set_main_arguments(std::vector<std::string> argv);

// Installs `process` for every shim (replaces the previous one). Not thread-safe against shims
// running at the same time.
void attach(Process process);

// The shim for `name` (a function or a data object such as stdout), or nullptr: the host part of
// an elf::Linker's ImportResolver.
void* lookup(std::string_view name);

// A system call made without libc's functions (syscall(), SVC #0 of AArch64 code), by its number on x86_64 or
// arm64: the result, or -errno. `function` gives libc's functions as that code has them (its own structures).
int64_t system_call(int64_t number, const uint64_t args[6], bool arm64, uintptr_t (*function)(std::string_view name));

// Whether `name` is one of the libraries the shims stand for (libc.so, libm.so, libdl.so,
// liblog.so and libz.so, by DT_NEEDED name or path): the Linker satisfies such a dependency with the host.
bool is_system_library(std::string_view name);
// What an elf::Linker opens: the library at `path`, none when there is no file.
elf::LibraryFile library_file(vfs::Vfs& v, const std::string& path);  // elf/elf_loader.h
// The application's targetSdkVersion (0: the platform's own), which some functions follow; also Android's default.
void set_target_sdk(int version);
int target_sdk();

// The arguments a printf format takes, by their type, in their order (that of their numbers with
// "%1$d"): what a caller with another va_list must convert (arm64).
enum class FormatArgument : uint8_t { kInteger, kDouble, kQuad };
std::vector<FormatArgument> format_arguments(const char* format);
std::vector<FormatArgument> format_arguments(const char32_t* format);

// net.cpp: a stream descriptor, closed by exec, whose other end is the Winsock socket `peer`, which the caller owns
// and closes; -1 with errno.
int loopback_descriptor(uintptr_t& peer);
// The calling thread's errno as the .so sees it (Linux values).
int& error_number();

}  // namespace aa::bionic
