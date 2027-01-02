#pragma once

#include <atomic>
#include <cstddef>
#include <cstdint>
#include <filesystem>
#include <map>
#include <memory>
#include <optional>
#include <set>
#include <shared_mutex>
#include <span>
#include <string>
#include <string_view>
#include <vector>

#include "image/aosp.h"
#include "image/filesystem.h"

// Virtual file system of an emulated Android process (ADR-005).
//
// The Android tree is assembled from mounts, matched by longest prefix:
//  - the system image, read-only, as the base layer ("/");
//  - APEX modules under /apex/<name>, opened on demand from /system/apex;
//  - the application's APK under /data/app/<package>, read-only, from memory;
//  - a host directory per application for writable areas (/data, /sdcard),
//    sandboxed: Linux names are encoded, reparse points refused, symbolic
//    links, sockets and FIFOs made by the application stored as marked host files;
//  - /dev (null, zero, random, urandom).
// Symbolic links are resolved at the VFS level, so they may cross mounts.
// Errors are Linux errno values (VfsError), never host error codes.
namespace aa::vfs {

// The uid that owns the application's files (stat): the application's (10000, u0_a0, or its
// system shared user's), set by whoever starts it.
inline uint32_t& owner_uid() {
  static uint32_t uid = 10000;
  return uid;
}

// The supplementary groups the system gives an application with the INTERNET permission: inet,
// everybody, its cache's group and the one all users' copies share (UserHandle.getCacheAppGid,
// getSharedAppGid).
std::vector<uint32_t> supplementary_groups();


// Linux errno values used by the VFS.
enum : int32_t {
  kEPERM = 1, kENOENT = 2, kEIO = 5, kENXIO = 6, kE2BIG = 7, kEBADF = 9, kEAGAIN = 11, kENOMEM = 12, kEACCES = 13, kEBUSY = 16, kEEXIST = 17, kEXDEV = 18, kENOTDIR = 20,
  kEISDIR = 21, kEINVAL = 22, kEMFILE = 24, kENOTTY = 25, kEFBIG = 27, kENOSPC = 28, kESPIPE = 29,
  kEROFS = 30, kERANGE = 34, kENAMETOOLONG = 36, kENOTEMPTY = 39, kELOOP = 40, kENODATA = 61, kEOPNOTSUPP = 95,
};

struct VfsError {
  int32_t err;
  std::string context;
};

enum class NodeType { kFile, kDirectory, kSymlink, kCharDevice, kSocket, kFifo };

class InotifyFile;  // inotify.h

// Descriptors a process may have open (RLIMIT_NOFILE, 32768 for zygote's
// children as init.rc sets it): EMFILE beyond.
constexpr size_t kMaxOpenFiles = 32768;

// Linux open(2) flags (x86_64 values, as published by OsConstants).
constexpr int32_t kO_ACCMODE = 03, kO_RDONLY = 0, kO_WRONLY = 01, kO_RDWR = 02, kO_CREAT = 0100, kO_EXCL = 0200,
                  kO_TRUNC = 01000, kO_APPEND = 02000, kO_NONBLOCK = 04000, kO_DIRECTORY = 0200000,
                  kO_NOFOLLOW = 0400000, kO_CLOEXEC = 02000000;

struct VStat {
  NodeType type = NodeType::kFile;
  uint32_t mode = 0;  // type and permission bits (S_IFREG | 0644...)
  uint64_t size = 0;
  uint64_t ino = 0;
  uint64_t nlink = 1;
  int64_t mtime = 0;  // seconds since the epoch
  uint32_t uid = 0, gid = 0;
  uint64_t dev = 0;
};

class OpenFile {
 public:
  virtual ~OpenFile() = default;
  virtual VStat stat() = 0;
  // Reads at `offset`; returns the number of bytes read (0 at the end).
  virtual size_t read(uint64_t offset, std::span<uint8_t> out) = 0;
  virtual size_t write(uint64_t offset, std::span<const uint8_t> data) = 0;
  virtual void truncate(uint64_t size) = 0;
  virtual void sync() {}
  virtual bool seekable() const { return true; }
  // The Windows socket behind this open file (a socket, or a pipe end made of one), -1 for any
  // other file: what the bionic shims send to and receive from.
  virtual intptr_t host_socket() const { return -1; }
  // When that Windows socket never blocks although the descriptor does, how long a transfer may wait: microseconds, -1 without
  // limit. 0: the Windows socket does what the descriptor says.
  virtual int64_t host_socket_wait([[maybe_unused]] bool sending) const { return 0; }
  // O_NONBLOCK put on the descriptor of such a socket, or taken away; false for any other file, whose Windows socket is to be told.
  virtual bool host_socket_nonblocking([[maybe_unused]] bool on) { return false; }
  // What a socket was made with, Linux's numbers (0: the protocol of its type); none for any other
  // file, the pipes and event descriptors that have a Windows socket behind them included.
  struct SocketKind {
    int32_t domain, type, protocol;
  };
  virtual std::optional<SocketKind> socket_kind() const { return std::nullopt; }
  std::atomic<bool> tagged{false};  // a socket in netd's map of tagged ones (TrafficStats.tagSocket)
  // The Windows file handle behind this open file (a file of the host's sandbox), nullptr for any
  // other: what another process receives, duplicated (ADR-011, a descriptor in a Parcel).
  virtual void* host_handle() const { return nullptr; }
  virtual bool host_readable() const { return false; }
  virtual bool host_writable() const { return false; }
  // Shared memory (ashmem, memfd, SharedMemory): the Windows section behind it (nullptr for any
  // other file), which mmap maps instead of copying, and which another process receives
  // duplicated; its size, and the protections ashmem still allows (ASHMEM_SET_PROT_MASK: PROT_*
  // bits, only ever reduced).
  virtual void* host_section() const { return nullptr; }
  virtual int32_t prot_mask() const { return 7; }
  virtual bool set_prot_mask(int32_t mask) { return false; }
  // flock(2)'s lock of this open file: 0, LOCK_SH (1) or LOCK_EX (2) (bionic/files.cpp).
  std::atomic<int32_t> flock_kind{0};
};

// An open file for a Windows file handle this process owns (received from another process).
std::shared_ptr<OpenFile> wrap_host_handle(void* handle, bool readable, bool writable);
// Shared memory of `size` bytes, zeroed (0: a memfd, which grows as it is written or truncated): a
// Windows section; read and write reach the same bytes as its mappings, in every process.
std::shared_ptr<OpenFile> shared_memory(uint64_t size);
// The shared memory of a section this process owns (received from another process).
std::shared_ptr<OpenFile> wrap_shared_memory(void* section, uint64_t size, int32_t prot_mask);

class Mount {
 public:
  virtual ~Mount() = default;
  // `rel` is the path inside the mount, "/"-separated and normalised ("/" is the root).
  virtual std::optional<VStat> lstat(const std::string& rel) = 0;
  virtual std::string readlink(const std::string& rel) = 0;
  virtual std::vector<std::string> list(const std::string& rel) = 0;
  virtual std::unique_ptr<OpenFile> open(const std::string& rel, int32_t flags, uint32_t mode) = 0;
  virtual void mkdir(const std::string& rel, uint32_t mode) { throw VfsError{kEROFS, rel}; }
  virtual void remove(const std::string& rel, bool directory) { throw VfsError{kEROFS, rel}; }
  virtual void rename(const std::string& from, const std::string& to) { throw VfsError{kEROFS, from}; }
  virtual void set_mtime(const std::string& rel, int64_t seconds) { throw VfsError{kEROFS, rel}; }
  // chmod(2) of `rel` (links followed by the caller).
  virtual void chmod(const std::string& rel, uint32_t mode) { throw VfsError{kEROFS, rel}; }
  // A symbolic link, socket or FIFO node at `rel` (a free name, the caller
  // checked) holding `data`: the link's target, an identity for the others.
  virtual void mknod(const std::string& rel, NodeType type, const std::string& data) { throw VfsError{kEROFS, rel}; }
  // Extended attributes (getxattr(2)…): none by default, as a file system without them
  // (ENODATA to read, EOPNOTSUPP to write). `flags`: XATTR_CREATE 1, XATTR_REPLACE 2.
  virtual std::vector<uint8_t> getxattr(const std::string& rel, const std::string& name) {
    throw VfsError{kENODATA, rel};
  }
  virtual void setxattr(const std::string& rel, const std::string& name, std::span<const uint8_t> value, int flags) {
    throw VfsError{kEOPNOTSUPP, rel};
  }
  virtual std::vector<std::string> listxattr(const std::string& rel) { return {}; }
  virtual void removexattr(const std::string& rel, const std::string& name) { throw VfsError{kENODATA, rel}; }
  // The open descriptor that the link `rel` stands for (/proc/self/fd/3): what it opens when its target is no path.
  virtual std::optional<int32_t> descriptor(const std::string& rel) { return std::nullopt; }
  // The data of a socket or FIFO node (EINVAL for any other node).
  virtual std::string node_data(const std::string& rel) { throw VfsError{kEINVAL, rel}; }
  virtual bool writable() const { return false; }
  // access(2) of a node that exists: EACCES to read one that only its stat is open of (SELinux, /sys), and whether it may
  // be written.
  virtual void require_readable(const std::string& rel) {}
  virtual bool writable_at(const std::string& rel) { return writable(); }
};

// Read-only view of a file system from an Android image.
std::unique_ptr<Mount> image_mount(std::shared_ptr<image::FileSystem> fs, std::string root = "/");
// APEX modules of a system image (/apex/<module>/...), opened on demand; `cache` keeps the
// decompressed ones between runs (null: inflated each time).
std::unique_ptr<Mount> apex_mount(std::shared_ptr<image::SystemImage> system,
                                  std::shared_ptr<const image::ApexCache> cache = nullptr);
// Read-only directory whose entries are regular files of an image under other
// names: `files` maps an entry name to a path in `fs` (missing ones are skipped).
std::unique_ptr<Mount> alias_mount(std::shared_ptr<image::FileSystem> fs, const std::map<std::string, std::string>& files);
// Read-only flat directory of files held in memory (`files` maps an entry
// name to its bytes), such as an application's APK under /data/app/<package>.
std::unique_ptr<Mount> memory_mount(std::map<std::string, std::shared_ptr<const std::vector<uint8_t>>> files);
// The same of files of the host, read where they are (`files` maps an entry name to its host file).
std::unique_ptr<Mount> host_files_mount(std::map<std::string, std::filesystem::path> files);
// A host directory (created if needed). Writable unless read_only. unlink and
// rename follow Linux even on open files: the name changes at once, open
// descriptors keep the file they had.
std::unique_ptr<Mount> host_mount(const std::filesystem::path& dir, bool read_only);
// For tests: false makes host areas use the fallback for file systems without
// POSIX semantics (FAT, Windows before 10 1709) instead of NTFS's.
void use_posix_file_semantics(bool enabled);
// /dev: null, zero, random, urandom.
std::unique_ptr<Mount> dev_mount();
// /proc, for the process whose tree `vfs` is (procfs.cpp).
class Vfs;
std::unique_ptr<Mount> proc_mount(Vfs& vfs);
// Process.setArgV0, called by the application's main thread: the process's name (/proc/self/cmdline) and, shortened as zygote
// does, this thread's.
void set_process_name(const std::string& name);
// The process that started this one (on Android, the zygote).
uint32_t parent_pid();

// Host encoding of a Linux file name (reversible): characters Windows refuses,
// '%' itself, trailing dots/spaces and reserved device names become %XX.
std::string encode_host_name(std::string_view name);
std::string decode_host_name(std::string_view name);

class Vfs {
 public:
  void mount(const std::string& prefix, std::unique_ptr<Mount> m);
  // The data directories of another package whose code runs in this process (a system
  // provider: /data/data, /data/user/0 and /data/user_de/0/<package>), as installd creates them,
  // under the application's host area (packages/<package>). False without a sandbox layout or
  // for an invalid package name; mounting twice is harmless.
  bool mount_package_data(const std::string& package);
  // The data directories of a package that shares this one's uid (android:sharedUserId): those its own processes use, which
  // on a phone each of the packages may read and write. Nothing for this process's own package.
  bool mount_shared_user_data(const std::string& package);
  // installd's destroyAppData: what an uninstalled package has on the host, its own area, what it left in those of the
  // applications that ran its code, and its directories of the shared storage; here too they are gone. False when something
  // stays, still open: again once the process that has it has ended. Nothing for this process's own package, whose area holds
  // the system's state.
  bool remove_package_data(const std::string& package);
  // The application's host area (the folder of its sandbox), empty without a sandbox layout:
  // host-only state such as the data of the WebView2 browser (ADR-010).
  std::filesystem::path host_area() const { return packages_root_.empty() ? packages_root_ : packages_root_.parent_path(); }

  // Absolute, normalised path ("." and ".." resolved lexically).
  static std::string normalize(std::string_view path, std::string_view cwd = "/");
  // Resolves symbolic links (all components, the last one when follow_last).
  // A link of /proc/self/fd whose file is no longer at its path, or never had one, stays as it is.
  std::string resolve(std::string_view path, bool follow_last = true);

  VStat stat(std::string_view path, bool follow = true);
  bool exists(std::string_view path);
  std::string readlink(std::string_view path);
  std::vector<std::string> list(std::string_view path);
  void mkdir(std::string_view path, uint32_t mode);
  void unlink(std::string_view path);
  void rmdir(std::string_view path);
  void rename(std::string_view from, std::string_view to);
  // symlink(2): `path` becomes a link to `target`, stored as given.
  void symlink(std::string_view target, std::string_view path);
  // A socket (bind of AF_UNIX) or FIFO (mkfifo) node at `path`, holding
  // `data`, an identity of the emulator's own (the bound socket, the pipe).
  void mknod(std::string_view path, NodeType type, std::string_view data);
  // The type of the node `path` names (links followed), with its data for a
  // socket or FIFO node.
  std::pair<NodeType, std::string> node(std::string_view path);
  // link(2): the checks of Linux, then EACCES, as Android's SELinux policy
  // grants applications no `link` permission on their files.
  void link(std::string_view from, std::string_view to);
  void set_mtime(std::string_view path, int64_t seconds, bool follow = true);
  // Extended attributes of `path` (links followed): those of the writable areas are kept (an
  // application's user.* attributes, as ext4 keeps them).
  std::vector<uint8_t> getxattr(std::string_view path, const std::string& name);
  void setxattr(std::string_view path, const std::string& name, std::span<const uint8_t> value, int flags);
  std::vector<std::string> listxattr(std::string_view path);
  void removexattr(std::string_view path, const std::string& name);
  // chmod(2) and fchmod(2). Of the permission bits only the owner's write bit is kept, for
  // files of the writable areas (the host's read-only attribute): the process is the owner
  // of its files, and a file it cannot write is one it made read-only. Directories keep
  // their mode.
  void chmod(std::string_view path, uint32_t mode);
  void fchmod(int32_t fd, uint32_t mode);
  bool writable(std::string_view path);
  // access(R_OK) of a name that exists.
  void require_readable(std::string_view path);
  // access(W_OK) of a name that exists, as far as the file systems go: EROFS, or EACCES in /data.
  void require_writable(std::string_view path);

  // File descriptors (3 and above; 0-2 are the standard streams). As in
  // POSIX, descriptors made by dup and dup2 share one open file description:
  // the file, its offset and its status flags.
  int32_t open(std::string_view path, int32_t flags, uint32_t mode);
  // A descriptor for an open file made outside the mount points (a socket):
  // the lowest free one, EMFILE beyond the limit.
  int32_t install(std::shared_ptr<OpenFile> file, int32_t flags, std::string path);
  int32_t dup(int32_t fd);
  // fcntl(F_DUPFD, F_DUPFD_CLOEXEC): the lowest free descriptor from `first` on.
  int32_t dup_from(int32_t fd, int32_t first, bool close_on_exec);
  // newfd (3 and above) refers to fd's open file description, closed first if open.
  void dup2(int32_t fd, int32_t newfd);
  void close(int32_t fd);
  bool is_open(int32_t fd) const { return fds_.count(fd) != 0; }
  // The open descriptors from `first` to `last`, in order (close_range).
  std::vector<int32_t> open_descriptors(int32_t first, int32_t last) const;
  // FD_CLOEXEC, a flag of the descriptor itself (not shared by dup): O_CLOEXEC sets it.
  bool close_on_exec(int32_t fd);
  void set_close_on_exec(int32_t fd, bool on);
  size_t read(int32_t fd, std::span<uint8_t> out);
  size_t write(int32_t fd, std::span<const uint8_t> data);
  size_t pread(int32_t fd, std::span<uint8_t> out, uint64_t offset);
  size_t pwrite(int32_t fd, std::span<const uint8_t> data, uint64_t offset);
  int64_t lseek(int32_t fd, int64_t offset, int32_t whence);
  uint64_t position(int32_t fd) { return fd_entry(fd).pos; }
  VStat fstat(int32_t fd);
  void ftruncate(int32_t fd, uint64_t size);
  void fsync(int32_t fd);
  int32_t open_flags(int32_t fd);
  // fcntl(F_SETFL): only O_APPEND and O_NONBLOCK change, as in Linux.
  void set_status_flags(int32_t fd, int32_t flags);
  std::string fd_path(int32_t fd);
  // The open file behind `fd`; stays usable after close (file mappings).
  std::shared_ptr<OpenFile> open_file(int32_t fd);
  // The open file description behind `fd`, opaque (EBADF), and a new
  // descriptor sharing it (EMFILE), as SCM_RIGHTS passes one: same file,
  // offset and status flags.
  std::shared_ptr<void> description(int32_t fd);
  int32_t install_description(std::shared_ptr<void> description);

  // inotify(7) (inotify.h): inotify_init1 (flags: O_NONBLOCK, O_CLOEXEC; a read never waits,
  // EAGAIN when no event is queued, which is what the libcore's only user, the
  // LinuxWatchService, asks for), inotify_add_watch (IN_ONLYDIR, IN_DONT_FOLLOW, IN_MASK_ADD,
  // IN_MASK_CREATE) and inotify_rm_watch. EINVAL for a descriptor that is not an inotify one.
  // `file`: the instance to install, when its reads and polls are native code's (net.cpp).
  int32_t inotify_init(int32_t flags, std::shared_ptr<InotifyFile> file = nullptr);
  int32_t inotify_add_watch(int32_t fd, std::string_view path, uint32_t mask);
  void inotify_rm_watch(int32_t fd, int32_t wd);
  // The inotify instance behind `fd` (EBADF, EINVAL).
  std::shared_ptr<InotifyFile> inotify(int32_t fd);

  // Whole-file helpers (tests, host code).
  std::vector<uint8_t> read_file(std::string_view path, uint64_t max_size = 64u << 20);
  void write_file(std::string_view path, std::span<const uint8_t> data);

 private:
  struct Located {
    Mount* mount;
    std::string rel;
  };
  // An open file description, shared by the descriptors dup made.
  struct Fd {
    std::shared_ptr<OpenFile> file;
    uint64_t pos = 0;
    int32_t flags = 0;
    std::string path;
  };
  Located locate(const std::string& resolved);
  std::optional<int32_t> descriptor_link(const std::string& resolved);  // what resolve() left: /proc/self/fd/<n>
  bool mount_ancestor(const std::string& resolved) const;  // strict parent of a mount point
  // A name to create: parent directory present (ENOENT, ENOTDIR), name free (EEXIST).
  void check_new_name(const std::string& resolved);
  // Runs `f`; a read-only file system's refusal becomes what a phone answers. The path is walked first: a missing name, or
  // for `creates` a missing parent, is ENOENT. In /data, which is writable there, what an application may not write is
  // another's or the system's: EACCES.
  template <class F>
  auto refusing(const std::string& resolved, bool creates, F f);
  Fd& fd_entry(int32_t fd);
  int32_t lowest_free_fd() const;
  // The inotify instances still open (pruned), for the changes the Vfs makes.
  std::vector<std::shared_ptr<InotifyFile>> watchers();
  void notify(const std::string& subject, uint32_t event, bool dir, uint32_t cookie = 0);
  bool is_directory(const std::string& resolved);

  std::map<std::string, std::unique_ptr<Mount>, std::greater<>> mounts_;  // longest prefix first
  std::vector<std::unique_ptr<Mount>> replaced_;  // former mounts: a call that found one may still use it
  // Mounts are added while the process runs (mount_package_data): lookups share, mount excludes.
  mutable std::shared_mutex mounts_lock_;
  std::filesystem::path packages_root_;  // host directory of other packages' data (make_android_vfs)
  friend void mount_application(Vfs& vfs, const struct LayoutOptions& options);
  std::map<int32_t, std::shared_ptr<Fd>> fds_;
  std::set<int32_t> close_on_exec_;
  std::vector<std::weak_ptr<InotifyFile>> inotify_;
  uint32_t next_cookie_ = 0;
};

// Standard layout of an Android process: base layer (system image or a
// read-only host directory such as an extracted boot class path), APEX
// modules, /data/app/<package>, /data/data/<package>, /data/user/0/<package>, /data/local/tmp,
// /sdcard and /dev, the writable areas living under `data_root`: one device, whose /data/app and
// /sdcard every process shares.
struct LayoutOptions {
  std::shared_ptr<image::SystemImage> system;  // optional
  std::shared_ptr<const image::ApexCache> apex_cache;  // optional: decompressed APEX modules kept between runs
  std::filesystem::path base_dir;              // used when no system image
  std::filesystem::path data_root;             // host directory for writable areas
  std::string package = "exec";
  // Sees every application's directory under /sdcard/Android/data and /sdcard/Android/obb
  // (system_server, the media and external storage providers); any other process, its own only.
  bool all_app_storage = false;
  // Files of /data/app/<package> (base.apk), served read-only from memory.
  std::map<std::string, std::shared_ptr<const std::vector<uint8_t>>> app_files;
  // The application's native libraries (libfoo.so -> bytes), served read-only from memory at
  // /data/app/<package>/lib/<native_abi_dir>, the nativeLibraryDir where the package manager
  // extracts them on a phone (x86_64, or arm64 for lib/arm64-v8a run by translation).
  std::map<std::string, std::shared_ptr<const std::vector<uint8_t>>> native_libs;
  std::string native_abi_dir = "x86_64";
  // The application launched from a file of the host, which only its own processes hold in memory:
  // the others find its APK too, /data/app/<package>/base.apk being any process's to read.
  std::string launched_package;
  std::filesystem::path launched_apk;
};
std::shared_ptr<Vfs> make_android_vfs(const LayoutOptions& options);
// The same in two steps, for a process that learns later which application it is (exec
// --prepared): what every process sees (/, /apex, /dev, the aconfig storage), then /data and the
// shared storage as options.package sees them.
std::shared_ptr<Vfs> make_device_vfs(const LayoutOptions& options);
void mount_application(Vfs& vfs, const LayoutOptions& options);

}  // namespace aa::vfs
