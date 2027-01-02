#define _CRT_RAND_S  // rand_s(): the system's cryptographic generator
#include "vfs/vfs.h"
#include "vfs/cpu_info.h"
#include "vfs/process_view.h"

#include "vfs/inotify.h"

#include <algorithm>
#include <cctype>
#include <atomic>
#include <cstdlib>
#include <chrono>
#include <cstddef>
#include <cstring>
#include <cwchar>
#include <mutex>
#include <stdexcept>

#include "common/bytes.h"
#include "common/file_io.h"
#include "common/log.h"
#include "common/text.h"

#ifdef _WIN32
#include <windows.h>
#endif

namespace aa::vfs {

namespace {

constexpr int kMaxSymlinks = 40;
constexpr size_t kMaxPath = 4096;
constexpr size_t kMaxName = 255;
// Timestamp of the files of an Android system image (2009-01-01, as built).
constexpr int64_t kImageTime = 1230768000;

constexpr uint32_t kIfReg = 0100000, kIfDir = 040000, kIfLnk = 0120000, kIfChr = 020000, kIfSock = 0140000,
                   kIfFifo = 010000;

std::vector<std::string> components(std::string_view path) {
  std::vector<std::string> out;
  for (auto& p : text::split(path, '/')) {
    if (!p.empty()) out.push_back(std::move(p));
  }
  return out;
}

// --- Image mount ---------------------------------------------------------------

// A file of an image too large to be worth reading whole when it is opened: read on demand.
class ImageSourceFile final : public OpenFile {
 public:
  ImageSourceFile(std::shared_ptr<const image::Source> data, VStat st) : data_(std::move(data)), st_(st) {}
  VStat stat() override { return st_; }
  size_t read(uint64_t offset, std::span<uint8_t> out) override {
    if (offset >= data_->size()) return 0;
    const size_t n = size_t(std::min<uint64_t>(out.size(), data_->size() - offset));
    try {
      data_->read(offset, out.first(n));
    } catch (const std::exception& e) {
      throw VfsError{kEIO, e.what()};
    }
    return n;
  }
  size_t write(uint64_t, std::span<const uint8_t>) override { throw VfsError{kEBADF, "write"}; }
  void truncate(uint64_t) override { throw VfsError{kEROFS, "truncate"}; }

 private:
  std::shared_ptr<const image::Source> data_;
  VStat st_;
};

class ImageFile final : public OpenFile {
 public:
  ImageFile(std::shared_ptr<const std::vector<uint8_t>> data, VStat st) : data_(std::move(data)), st_(st) {}
  VStat stat() override { return st_; }
  size_t read(uint64_t offset, std::span<uint8_t> out) override {
    if (st_.type == NodeType::kDirectory) throw VfsError{kEISDIR, "read"};
    if (offset >= data_->size()) return 0;
    size_t n = std::min<size_t>(out.size(), data_->size() - size_t(offset));
    std::memcpy(out.data(), data_->data() + offset, n);
    return n;
  }
  size_t write(uint64_t, std::span<const uint8_t>) override { throw VfsError{kEBADF, "write"}; }
  void truncate(uint64_t) override { throw VfsError{kEROFS, "truncate"}; }

 private:
  std::shared_ptr<const std::vector<uint8_t>> data_;
  VStat st_;
};

VStat to_vstat(const image::Stat& s) {
  VStat v;
  v.ino = s.inode;
  v.size = s.size;
  v.mtime = kImageTime;
  v.mode = s.mode;
  switch (s.type) {
    case image::FileType::kDirectory: v.type = NodeType::kDirectory; v.nlink = 2; break;
    case image::FileType::kSymlink: v.type = NodeType::kSymlink; break;
    case image::FileType::kRegular: v.type = NodeType::kFile; break;
    default: v.type = NodeType::kCharDevice; break;
  }
  if ((v.mode & 0170000) == 0) {
    v.mode |= v.type == NodeType::kDirectory ? kIfDir : v.type == NodeType::kSymlink ? kIfLnk : kIfReg;
  }
  return v;
}

class ImageMount final : public Mount {
 public:
  ImageMount(std::shared_ptr<image::FileSystem> fs, std::string root) : fs_(std::move(fs)), root_(std::move(root)) {}

  std::optional<VStat> lstat(const std::string& rel) override {
    try {
      auto st = fs_->stat(path(rel), false);
      if (!st) return std::nullopt;
      return to_vstat(*st);
    } catch (const FormatError& e) {
      throw VfsError{kEIO, e.what()};
    }
  }
  std::string readlink(const std::string& rel) override {
    auto st = lstat(rel);
    if (!st) throw VfsError{kENOENT, rel};
    if (st->type != NodeType::kSymlink) throw VfsError{kEINVAL, rel};
    try {
      return fs_->read_link(st->ino);
    } catch (const FormatError& e) {
      throw VfsError{kEIO, e.what()};
    }
  }
  std::vector<std::string> list(const std::string& rel) override {
    auto st = lstat(rel);
    if (!st) throw VfsError{kENOENT, rel};
    if (st->type != NodeType::kDirectory) throw VfsError{kENOTDIR, rel};
    std::vector<std::string> out;
    try {
      for (const auto& e : fs_->directory(st->ino)->entries) out.push_back(e.name);
    } catch (const FormatError& e) {
      throw VfsError{kEIO, e.what()};
    }
    return out;
  }
  std::unique_ptr<OpenFile> open(const std::string& rel, int32_t flags, uint32_t) override {
    if ((flags & kO_ACCMODE) != kO_RDONLY || (flags & (kO_TRUNC | kO_APPEND))) throw VfsError{kEROFS, rel};
    auto st = lstat(rel);
    if (!st) {
      if (flags & kO_CREAT) throw VfsError{kEROFS, rel};
      throw VfsError{kENOENT, rel};
    }
    if ((flags & kO_CREAT) && (flags & kO_EXCL)) throw VfsError{kEEXIST, rel};
    if (st->type == NodeType::kDirectory) {
      return std::make_unique<ImageFile>(std::make_shared<const std::vector<uint8_t>>(), *st);
    }
    if ((flags & kO_DIRECTORY)) throw VfsError{kENOTDIR, rel};
    if (st->type == NodeType::kFile && st->size > kWholeFile && fs_->opens_in_place()) {
      try {
        return std::make_unique<ImageSourceFile>(fs_->open_inode(st->ino, 1ull << 30), *st);
      } catch (const FormatError& e) {
        throw VfsError{kEIO, e.what()};
      }
    }
    return std::make_unique<ImageFile>(content(*st), *st);
  }

 private:
  // Files up to this size are read at once when opened, and kept.
  static constexpr uint64_t kWholeFile = 256u << 10;

  std::string path(const std::string& rel) const {
    if (root_ == "/") return rel;
    return rel == "/" ? root_ : root_ + rel;
  }
  // File contents are cached per inode (images are immutable).
  std::shared_ptr<const std::vector<uint8_t>> content(const VStat& st) {
    auto it = cache_.find(st.ino);
    if (it != cache_.end()) return it->second;
    std::shared_ptr<const std::vector<uint8_t>> data;
    try {
      data = std::make_shared<const std::vector<uint8_t>>(fs_->read_inode(st.ino, 1ull << 30));
    } catch (const FormatError& e) {
      throw VfsError{kEIO, e.what()};
    }
    cached_bytes_ += data->size();
    if (cached_bytes_ > (512ull << 20)) {  // keep the cache bounded
      cache_.clear();
      cached_bytes_ = data->size();
    }
    cache_[st.ino] = data;
    return data;
  }

  std::shared_ptr<image::FileSystem> fs_;
  std::string root_;
  std::map<uint64_t, std::shared_ptr<const std::vector<uint8_t>>> cache_;
  uint64_t cached_bytes_ = 0;
};

// --- Alias mount -------------------------------------------------------------------------

// A flat, read-only directory of image files exposed under other names.
class AliasMount final : public Mount {
 public:
  AliasMount(std::shared_ptr<image::FileSystem> fs, std::map<std::string, std::string> files)
      : image_(std::move(fs), "/"), files_(std::move(files)) {}

  std::optional<VStat> lstat(const std::string& rel) override {
    if (rel == "/") return root_stat();
    const std::string* target = find(rel);
    if (!target) return std::nullopt;
    return image_.lstat(*target);
  }
  std::string readlink(const std::string& rel) override { throw VfsError{lstat(rel) ? kEINVAL : kENOENT, rel}; }
  std::vector<std::string> list(const std::string& rel) override {
    if (rel != "/") throw VfsError{lstat(rel) ? kENOTDIR : kENOENT, rel};
    std::vector<std::string> names;
    for (const auto& [name, target] : files_) names.push_back(name);
    return names;
  }
  std::unique_ptr<OpenFile> open(const std::string& rel, int32_t flags, uint32_t mode) override {
    if (rel == "/") {
      if ((flags & kO_ACCMODE) != kO_RDONLY) throw VfsError{kEISDIR, rel};
      return std::make_unique<ImageFile>(std::make_shared<const std::vector<uint8_t>>(), root_stat());
    }
    const std::string* target = find(rel);
    if (!target) throw VfsError{(flags & kO_CREAT) ? kEROFS : kENOENT, rel};
    return image_.open(*target, flags, mode);
  }

 private:
  static VStat root_stat() {
    VStat v;
    v.type = NodeType::kDirectory;
    v.mode = kIfDir | 0755;
    v.nlink = 2;
    v.mtime = kImageTime;
    v.ino = 1;
    return v;
  }
  const std::string* find(const std::string& rel) const {
    auto it = files_.find(rel.substr(1));
    return it == files_.end() ? nullptr : &it->second;
  }

  ImageMount image_;
  std::map<std::string, std::string> files_;
};

// --- Memory mount ----------------------------------------------------------------------

// A flat, read-only directory of files held in memory.
class MemoryMount final : public Mount {
 public:
  using Files = std::map<std::string, std::shared_ptr<const std::vector<uint8_t>>>;
  explicit MemoryMount(Files files) : files_(std::move(files)) {}

  std::optional<VStat> lstat(const std::string& rel) override {
    if (rel == "/") return root_stat();
    auto it = files_.find(rel.substr(1));
    if (it == files_.end()) return std::nullopt;
    return file_stat(it);
  }
  std::string readlink(const std::string& rel) override { throw VfsError{lstat(rel) ? kEINVAL : kENOENT, rel}; }
  std::vector<std::string> list(const std::string& rel) override {
    if (rel != "/") throw VfsError{lstat(rel) ? kENOTDIR : kENOENT, rel};
    std::vector<std::string> names;
    for (const auto& [name, data] : files_) names.push_back(name);
    return names;
  }
  std::unique_ptr<OpenFile> open(const std::string& rel, int32_t flags, uint32_t) override {
    if (rel == "/") {
      if ((flags & kO_ACCMODE) != kO_RDONLY) throw VfsError{kEISDIR, rel};
      return std::make_unique<ImageFile>(std::make_shared<const std::vector<uint8_t>>(), root_stat());
    }
    auto it = files_.find(rel.substr(1));
    if (it == files_.end()) throw VfsError{(flags & kO_CREAT) ? kEROFS : kENOENT, rel};
    if ((flags & kO_ACCMODE) != kO_RDONLY || (flags & kO_TRUNC)) throw VfsError{kEROFS, rel};
    if (flags & kO_DIRECTORY) throw VfsError{kENOTDIR, rel};
    return std::make_unique<ImageFile>(it->second, file_stat(it));
  }

 private:
  static VStat root_stat() {
    VStat v;
    v.type = NodeType::kDirectory;
    v.mode = kIfDir | 0755;
    v.nlink = 2;
    v.mtime = kImageTime;
    v.ino = 1;
    return v;
  }
  VStat file_stat(Files::const_iterator it) const {
    VStat v;
    v.mode = kIfReg | 0644;
    v.size = it->second->size();
    v.mtime = kImageTime;
    v.ino = 2 + uint64_t(std::distance(files_.begin(), it));
    return v;
  }

  Files files_;
};

// --- APEX mount ------------------------------------------------------------------------

class ApexMount final : public Mount {
 public:
  ApexMount(std::shared_ptr<image::SystemImage> system, std::shared_ptr<const image::ApexCache> cache)
      : system_(std::move(system)), cache_(std::move(cache)) {}

  std::optional<VStat> lstat(const std::string& rel) override {
    if (rel == "/") return root_stat();
    auto [mod, inner] = split(rel);
    Mount* m = module(mod);
    if (!m) return std::nullopt;
    return m->lstat(inner);
  }
  std::string readlink(const std::string& rel) override {
    auto [mod, inner] = split(rel);
    Mount* m = module(mod);
    if (!m) throw VfsError{kENOENT, rel};
    return m->readlink(inner);
  }
  std::vector<std::string> list(const std::string& rel) override {
    if (rel == "/") {
      std::vector<std::string> names;
      for (const auto& e : system_->apex_entries()) {
        std::string n = e.name;
        for (const char* ext : {".capex", ".apex"}) {
          if (text::ends_with(n, ext)) n.resize(n.size() - std::strlen(ext));
        }
        if (std::find(names.begin(), names.end(), n) == names.end()) names.push_back(n);
      }
      return names;
    }
    auto [mod, inner] = split(rel);
    Mount* m = module(mod);
    if (!m) throw VfsError{kENOENT, rel};
    return m->list(inner);
  }
  std::unique_ptr<OpenFile> open(const std::string& rel, int32_t flags, uint32_t mode) override {
    if (rel == "/") {
      if ((flags & kO_ACCMODE) != kO_RDONLY) throw VfsError{kEISDIR, rel};
      return std::make_unique<ImageFile>(std::make_shared<const std::vector<uint8_t>>(), root_stat());
    }
    auto [mod, inner] = split(rel);
    Mount* m = module(mod);
    if (!m) throw VfsError{(flags & kO_CREAT) ? kEROFS : kENOENT, rel};
    return m->open(inner, flags, mode);
  }

 private:
  static VStat root_stat() {
    VStat v;
    v.type = NodeType::kDirectory;
    v.mode = kIfDir | 0755;
    v.nlink = 2;
    v.mtime = kImageTime;
    v.ino = 1;
    return v;
  }
  static std::pair<std::string, std::string> split(const std::string& rel) {
    size_t slash = rel.find('/', 1);
    if (slash == std::string::npos) return {rel.substr(1), "/"};
    return {rel.substr(1, slash - 1), rel.substr(slash)};
  }
  // The file of each module of /system/apex by its manifest name, read once without opening the
  // payloads (apexd's scan): a module is then opened alone. File names need not be the module's
  // (com.google.android.art.capex holds com.android.art on a GMS image).
  const std::map<std::string, std::string>& index() {
    if (indexed_) return index_;
    indexed_ = true;
    std::string dir = system_->fs_path("/system/apex");
    for (const auto& e : system_->apex_entries()) {
      try {
        image::Stat st = system_->fs().stat_inode(e.inode);
        std::string name;
        if (st.type == image::FileType::kDirectory) {
          name = image::parse_apex_manifest(system_->fs().read_file(dir + "/" + e.name + "/apex_manifest.pb", 1u << 20)).name;
        } else if (text::ends_with(e.name, ".apex") || text::ends_with(e.name, ".capex")) {
          name = image::read_apex_manifest(system_->fs().open_inode(e.inode, 1ull << 30)).name;
        }
        if (!name.empty() && !index_.count(name)) index_[name] = e.name;
      } catch (const FormatError&) {
        continue;
      }
    }
    return index_;
  }

  // Opens (once) the APEX whose manifest name is `name`.
  Mount* module(const std::string& name) {
    auto it = modules_.find(name);
    if (it != modules_.end()) return it->second.get();
    if (name.empty() || name.size() > kMaxName) return nullptr;
    std::unique_ptr<Mount> found;
    std::string dir = system_->fs_path("/system/apex");
    auto where = index().find(name);
    std::vector<image::DirEntry> entries;
    if (where != index_.end()) {
      for (const auto& e : system_->apex_entries()) {
        if (e.name == where->second) entries.push_back(e);
      }
    }
    for (const auto& e : entries) {
      try {
        image::Stat st = system_->fs().stat_inode(e.inode);
        if (st.type == image::FileType::kDirectory) {
          auto manifest = image::parse_apex_manifest(system_->fs().read_file(dir + "/" + e.name + "/apex_manifest.pb", 1u << 20));
          if (manifest.name != name) continue;
          // Flattened APEX: a directory of the system image.
          found = image_mount(std::shared_ptr<image::FileSystem>(system_, const_cast<image::FileSystem*>(&system_->fs())),
                              dir + "/" + e.name);
          break;
        }
        if (!text::ends_with(e.name, ".apex") && !text::ends_with(e.name, ".capex")) continue;
        const auto start = std::chrono::steady_clock::now();
        auto apex = std::make_shared<image::Apex>(image::open_apex(system_->fs().open_inode(e.inode, 1ull << 30), cache_.get()));
        log::debug("vfs", "module APEX ouvert : " + e.name + " en " +
                              std::to_string(std::chrono::duration_cast<std::chrono::milliseconds>(
                                                 std::chrono::steady_clock::now() - start).count()) + " ms" +
                              (apex->cached ? " (déjà décompressé)" : ""));
        if (apex->manifest.name != name) continue;
        found = image_mount(std::shared_ptr<image::FileSystem>(apex, apex->fs.get()), "/");
        break;
      } catch (const FormatError&) {
        continue;
      }
    }
    Mount* raw = found.get();
    modules_[name] = std::move(found);  // remember misses too
    return raw;
  }

  std::shared_ptr<image::SystemImage> system_;
  std::shared_ptr<const image::ApexCache> cache_;
  std::map<std::string, std::unique_ptr<Mount>> modules_;
  std::map<std::string, std::string> index_;  // manifest name -> file of /system/apex
  bool indexed_ = false;
};

// --- Host mount ----------------------------------------------------------------------------

bool reserved_device_name(std::string_view name) {
  std::string base(name.substr(0, name.find('.')));
  for (auto& c : base) c = char(std::toupper(static_cast<unsigned char>(c)));
  static const char* reserved[] = {"CON", "PRN", "AUX", "NUL", "CONIN$", "CONOUT$"};
  for (const char* r : reserved) {
    if (base == r) return true;
  }
  if (base.size() == 4 && (base.compare(0, 3, "COM") == 0 || base.compare(0, 3, "LPT") == 0) && base[3] >= '0' &&
      base[3] <= '9') {
    return true;
  }
  return false;
}

#ifdef _WIN32
// A host file's inode number: it follows the file when it is renamed, and another file in its place has another.
uint64_t host_file_index(const BY_HANDLE_FILE_INFORMATION& info) {
  return (uint64_t(info.nFileIndexHigh) << 32) | info.nFileIndexLow;
}
int64_t host_mtime(const BY_HANDLE_FILE_INFORMATION& info) {  // in seconds since the epoch
  const uint64_t t = (uint64_t(info.ftLastWriteTime.dwHighDateTime) << 32) | info.ftLastWriteTime.dwLowDateTime;
  return int64_t(t - 116444736000000000ull) / 10000000;
}
#endif

class HostFile : public OpenFile {
 public:
  HostFile(void* handle, bool readable, bool writable) : h_(handle), readable_(readable), writable_(writable) {}
  ~HostFile() override {
#ifdef _WIN32
    if (h_) CloseHandle(static_cast<HANDLE>(h_));
#endif
  }
  VStat stat() override {
    VStat v;
#ifdef _WIN32
    BY_HANDLE_FILE_INFORMATION info;
    if (!GetFileInformationByHandle(static_cast<HANDLE>(h_), &info)) throw VfsError{kEIO, "fstat"};
    v.size = (uint64_t(info.nFileSizeHigh) << 32) | info.nFileSizeLow;
    v.ino = host_file_index(info);
    v.mtime = host_mtime(info);
    v.type = NodeType::kFile;
    v.mode = kIfReg | 0660;
    v.uid = v.gid = owner_uid();
#endif
    return v;
  }
  size_t read(uint64_t offset, std::span<uint8_t> out) override {
    if (!readable_) throw VfsError{kEBADF, "read"};
#ifdef _WIN32
    OVERLAPPED ov{};
    ov.Offset = DWORD(offset);
    ov.OffsetHigh = DWORD(offset >> 32);
    DWORD got = 0;
    if (!ReadFile(static_cast<HANDLE>(h_), out.data(), DWORD(std::min<size_t>(out.size(), 1u << 30)), &got, &ov)) {
      if (GetLastError() == ERROR_HANDLE_EOF) return 0;
      throw VfsError{kEIO, "read"};
    }
    return got;
#else
    return 0;
#endif
  }
  size_t write(uint64_t offset, std::span<const uint8_t> data) override {
    if (!writable_) throw VfsError{kEBADF, "write"};
#ifdef _WIN32
    OVERLAPPED ov{};
    ov.Offset = DWORD(offset);
    ov.OffsetHigh = DWORD(offset >> 32);
    DWORD done = 0;
    if (!WriteFile(static_cast<HANDLE>(h_), data.data(), DWORD(std::min<size_t>(data.size(), 1u << 30)), &done, &ov)) {
      throw VfsError{GetLastError() == ERROR_DISK_FULL ? kENOSPC : kEIO, "write"};
    }
    return done;
#else
    return 0;
#endif
  }
  void truncate(uint64_t size) override {
    if (!writable_) throw VfsError{kEINVAL, "truncate"};
#ifdef _WIN32
    FILE_END_OF_FILE_INFO info;
    info.EndOfFile.QuadPart = LONGLONG(size);
    if (!SetFileInformationByHandle(static_cast<HANDLE>(h_), FileEndOfFileInfo, &info, sizeof info)) {
      throw VfsError{kEIO, "truncate"};
    }
#endif
  }
  void sync() override {
#ifdef _WIN32
    if (writable_) FlushFileBuffers(static_cast<HANDLE>(h_));
#endif
  }
  void* host_handle() const override { return h_; }
  bool host_readable() const override { return readable_; }
  bool host_writable() const override { return writable_; }

 private:
  void* h_;
  bool readable_, writable_;
};

// Linux lets a program delete or replace a file that is still open: the name
// changes at once and open descriptors keep the file they had. SQLite,
// AtomicFile and SharedPreferences rely on it. Windows's default marks the file
// "delete pending" instead: the name stays taken until the last handle closes,
// and creating the file again fails. NTFS offers the Linux behaviour since
// Windows 10 1709 (FileDispositionInfoEx, FileRenameInfoEx); elsewhere the
// file is first moved into a hidden directory of the area, then deleted when
// its last handle closes.
std::atomic<bool> g_posix_semantics{true};

#ifdef _WIN32
constexpr DWORD kDispositionDelete = 0x1, kDispositionPosix = 0x2, kDispositionIgnoreReadOnly = 0x10;
constexpr DWORD kRenameReplace = 0x1, kRenamePosix = 0x2, kRenameIgnoreReadOnly = 0x40;
constexpr auto kFileDispositionInfoEx = FILE_INFO_BY_HANDLE_CLASS(21);
constexpr auto kFileRenameInfoEx = FILE_INFO_BY_HANDLE_CLASS(22);
// Host name of the hidden directory: "%%" never occurs in an encoded name.
constexpr wchar_t kTrashName[] = L"%%corbeille";

int32_t host_errno(DWORD e) {
  switch (e) {
    case ERROR_FILE_NOT_FOUND:
    case ERROR_PATH_NOT_FOUND: return kENOENT;
    case ERROR_ACCESS_DENIED: return kEACCES;
    case ERROR_SHARING_VIOLATION: return kEBUSY;
    case ERROR_DIR_NOT_EMPTY: return kENOTEMPTY;
    case ERROR_DISK_FULL: return kENOSPC;
    default: return kEIO;
  }
}

// An existing file or directory, opened only to delete or rename it.
HANDLE open_for_delete(const std::filesystem::path& p) {
  return CreateFileW(p.c_str(), DELETE | FILE_READ_ATTRIBUTES, FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE,
                     nullptr, OPEN_EXISTING, FILE_FLAG_BACKUP_SEMANTICS | FILE_FLAG_OPEN_REPARSE_POINT, nullptr);
}

// Whether two host paths name the same file: NTFS ignores case ("a" and "A"),
// and 8.3 short names alias long ones.
bool same_host_file(const std::filesystem::path& a, const std::filesystem::path& b) {
  auto id = [](const std::filesystem::path& p, BY_HANDLE_FILE_INFORMATION& info) {
    HANDLE h = CreateFileW(p.c_str(), FILE_READ_ATTRIBUTES, FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE,
                           nullptr, OPEN_EXISTING, FILE_FLAG_BACKUP_SEMANTICS | FILE_FLAG_OPEN_REPARSE_POINT, nullptr);
    if (h == INVALID_HANDLE_VALUE) return false;
    bool ok = GetFileInformationByHandle(h, &info);
    CloseHandle(h);
    return ok;
  };
  BY_HANDLE_FILE_INFORMATION x, y;
  return id(a, x) && id(b, y) && x.dwVolumeSerialNumber == y.dwVolumeSerialNumber &&
         x.nFileIndexHigh == y.nFileIndexHigh && x.nFileIndexLow == y.nFileIndexLow;
}

// unlink(2) of a regular file.
void host_unlink(const std::filesystem::path& p, const std::filesystem::path& trash_dir, const std::string& rel) {
  if (g_posix_semantics) {
    HANDLE h = open_for_delete(p);
    if (h == INVALID_HANDLE_VALUE) throw VfsError{host_errno(GetLastError()), rel};
    struct {
      DWORD flags;  // FILE_DISPOSITION_INFO_EX
    } info{kDispositionDelete | kDispositionPosix | kDispositionIgnoreReadOnly};
    bool done = SetFileInformationByHandle(h, kFileDispositionInfoEx, &info, sizeof info);
    CloseHandle(h);
    if (done) return;
  }
  // Fallback: out of the way under a unique name, then deleted on last close.
  static std::atomic<uint32_t> counter{0};
  CreateDirectoryW(trash_dir.c_str(), nullptr);
  wchar_t name[64];
  swprintf(name, 64, L"%lx-%llx-%x", GetCurrentProcessId(), (unsigned long long)GetTickCount64(), unsigned(++counter));
  std::filesystem::path parked = trash_dir / name;
  if (!MoveFileExW(p.c_str(), parked.c_str(), 0)) throw VfsError{host_errno(GetLastError()), rel};
  // unlink(2) ignores the file's own mode: a read-only file goes too.
  DWORD attrs = GetFileAttributesW(parked.c_str());
  if (attrs != INVALID_FILE_ATTRIBUTES && (attrs & 0x1)) SetFileAttributesW(parked.c_str(), attrs & ~DWORD(0x1));
  DeleteFileW(parked.c_str());
}

// rename(2) between two names of the same area; `to`, if it exists, is a file.
void host_rename(const std::filesystem::path& from, const std::filesystem::path& to, bool replace,
                 const std::filesystem::path& trash_dir, const std::string& rel) {
  if (g_posix_semantics) {
    HANDLE h = open_for_delete(from);
    if (h == INVALID_HANDLE_VALUE) throw VfsError{host_errno(GetLastError()), rel};
    // FILE_RENAME_INFO, with the flags of FileRenameInfoEx in place of ReplaceIfExists.
    struct Info {
      DWORD flags;
      HANDLE root;
      DWORD length;
      WCHAR name[1];
    };
    std::wstring target = to.wstring();
    std::vector<uint8_t> buf(offsetof(Info, name) + (target.size() + 1) * sizeof(WCHAR));
    auto* info = reinterpret_cast<Info*>(buf.data());
    info->flags = kRenameReplace | kRenamePosix | kRenameIgnoreReadOnly;
    info->root = nullptr;
    info->length = DWORD(target.size() * sizeof(WCHAR));
    std::memcpy(info->name, target.c_str(), (target.size() + 1) * sizeof(WCHAR));
    bool done = SetFileInformationByHandle(h, kFileRenameInfoEx, info, DWORD(buf.size()));
    CloseHandle(h);
    if (done) return;
  }
  // Fallback: the target leaves first (not atomic, but open files survive).
  if (replace) host_unlink(to, trash_dir, rel);
  if (!MoveFileExW(from.c_str(), to.c_str(), 0)) throw VfsError{host_errno(GetLastError()), rel};
}
#endif

// Host attributes (FILE_ATTRIBUTE_*) of `p`; 0 when unknown or off Windows.
constexpr uint32_t kAttrReadOnly = 0x1, kAttrSystem = 0x4, kAttrReparse = 0x400;
uint32_t host_attributes(const std::filesystem::path& p) {
#ifdef _WIN32
  DWORD attrs = GetFileAttributesW(p.c_str());
  return attrs == INVALID_FILE_ATTRIBUTES ? 0 : attrs;
#else
  (void)p;
  return 0;
#endif
}

// Nodes made in host areas that Windows lacks (symbolic links, sockets,
// FIFOs): a host file with the SYSTEM attribute whose content is the node's
// marker then its data, as Cygwin stores symbolic links. NTFS's own links need
// a privilege, and host areas never follow reparse points.
struct NodeMarker {
  NodeType type;
  std::string_view magic;
};
constexpr NodeMarker kNodeMarkers[] = {
    {NodeType::kSymlink, "!<symlink>"}, {NodeType::kSocket, "!<socket>"}, {NodeType::kFifo, "!<fifo>"}};
constexpr size_t kMaxMagic = 10;

struct HostNode {
  NodeType type;
  std::string data;
};

// The node stored in `p`, nullopt for an ordinary file.
std::optional<HostNode> host_node(const std::filesystem::path& p) {
#ifdef _WIN32
  HANDLE h = CreateFileW(p.c_str(), GENERIC_READ, FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE, nullptr,
                         OPEN_EXISTING, FILE_FLAG_OPEN_REPARSE_POINT, nullptr);
  if (h == INVALID_HANDLE_VALUE) return std::nullopt;
  std::string data(kMaxMagic + kMaxPath, '\0');  // data is shorter than PATH_MAX
  DWORD got = 0;
  bool ok = ReadFile(h, data.data(), DWORD(data.size()), &got, nullptr);
  CloseHandle(h);
  if (!ok || got >= data.size()) return std::nullopt;
  data.resize(got);
  for (const NodeMarker& m : kNodeMarkers) {
    if (data.size() > m.magic.size() && data.compare(0, m.magic.size(), m.magic) == 0) {
      return HostNode{m.type, data.substr(m.magic.size())};
    }
  }
  return std::nullopt;
#else
  (void)p;
  return std::nullopt;
#endif
}

// The applications' own directories of the shared storage, as `package` sees them: it finds its
// own under /Android/data and /Android/obb and no other (MediaProvider's FUSE file system answers
// ENOENT there, isUidAllowedAccessToDataOrObbPathForFuse). Names compare without case, as the
// host's file system does.
class AppStoragePolicy {
 public:
  explicit AppStoragePolicy(std::string package) : package_(lower(package)) {}
  bool hidden(const std::string& rel) const {
    auto c = components(rel);
    return c.size() >= 3 && holds_apps(c) && lower(c[2]) != package_;
  }
  // The directories that hold those of the applications: renamed, they would show them.
  bool pinned(const std::string& rel) const {
    auto c = components(rel);
    return (c.size() == 1 && lower(c[0]) == "android") || (c.size() == 2 && holds_apps(c));
  }

 private:
  static std::string lower(std::string s) {
    for (char& c : s) {
      if (c >= 'A' && c <= 'Z') c = char(c - 'A' + 'a');
    }
    return s;
  }
  static bool holds_apps(const std::vector<std::string>& c) {
    std::string second = lower(c[1]);
    return lower(c[0]) == "android" && (second == "data" || second == "obb");
  }
  std::string package_;
};

// Files of the host, read-only, as an image's: the same stat() by name and once open.
class HostFilesMount final : public Mount {
 public:
  using Files = std::map<std::string, std::filesystem::path>;
  explicit HostFilesMount(Files files) : files_(std::move(files)) {}

  std::optional<VStat> lstat(const std::string& rel) override {
    if (rel == "/") {
      VStat v;
      v.type = NodeType::kDirectory;
      v.mode = kIfDir | 0755;
      v.nlink = 2;
      v.mtime = kImageTime;
      v.ino = 1;
      return v;
    }
    auto it = files_.find(rel.substr(1));
    if (it == files_.end()) return std::nullopt;
    std::error_code ec;
    const uint64_t size = std::filesystem::file_size(it->second, ec);
    if (ec) return std::nullopt;
    return file_stat(size, 2 + uint64_t(std::distance(files_.begin(), it)));
  }
  std::string readlink(const std::string& rel) override { throw VfsError{lstat(rel) ? kEINVAL : kENOENT, rel}; }
  std::vector<std::string> list(const std::string& rel) override {
    if (rel != "/") throw VfsError{lstat(rel) ? kENOTDIR : kENOENT, rel};
    std::vector<std::string> names;
    for (const auto& [name, path] : files_) names.push_back(name);
    return names;
  }
  std::unique_ptr<OpenFile> open(const std::string& rel, int32_t flags, uint32_t) override {
    const std::optional<VStat> st = lstat(rel);
    if (!st) throw VfsError{(flags & kO_CREAT) ? kEROFS : kENOENT, rel};
    if (st->type == NodeType::kDirectory) {
      if ((flags & kO_ACCMODE) != kO_RDONLY) throw VfsError{kEISDIR, rel};
      return std::make_unique<ImageFile>(std::make_shared<const std::vector<uint8_t>>(), *st);
    }
    if ((flags & kO_ACCMODE) != kO_RDONLY || (flags & kO_TRUNC)) throw VfsError{kEROFS, rel};
    if (flags & kO_DIRECTORY) throw VfsError{kENOTDIR, rel};
#ifdef _WIN32
    HANDLE h = CreateFileW(files_.at(rel.substr(1)).c_str(), GENERIC_READ,
                           FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE, nullptr, OPEN_EXISTING,
                           FILE_ATTRIBUTE_NORMAL, nullptr);
    if (h == INVALID_HANDLE_VALUE) throw VfsError{host_errno(GetLastError()), rel};
    return std::make_unique<File>(h, *st);
#else
    throw VfsError{kEIO, rel};
#endif
  }

 private:
  class File final : public HostFile {
   public:
    File(void* handle, VStat st) : HostFile(handle, true, false), st_(st) {}
    VStat stat() override { return st_; }

   private:
    VStat st_;
  };
  static VStat file_stat(uint64_t size, uint64_t ino) {
    VStat v;
    v.mode = kIfReg | 0644;
    v.size = size;
    v.mtime = kImageTime;
    v.ino = ino;
    return v;
  }

  Files files_;
};

class HostMount final : public Mount {
 public:
  HostMount(std::filesystem::path dir, bool read_only, std::optional<AppStoragePolicy> policy = std::nullopt)
      : root_(std::move(dir)), read_only_(read_only), policy_(std::move(policy)) {
    std::error_code ec;
    if (!read_only_) std::filesystem::create_directories(root_, ec);
  }
  bool writable() const override { return !read_only_; }

  void chmod(const std::string& rel, uint32_t mode) override {
    if (read_only_) throw VfsError{kEROFS, rel};
    auto st = lstat(rel);
    if (!st) throw VfsError{kENOENT, rel};
    if (st->type != NodeType::kFile) return;  // directories and nodes keep their mode
#ifdef _WIN32
    std::filesystem::path p = host(rel);
    DWORD attrs = GetFileAttributesW(p.c_str());
    if (attrs == INVALID_FILE_ATTRIBUTES) throw VfsError{host_errno(GetLastError()), rel};
    DWORD wanted = (mode & 0200) ? (attrs & ~DWORD(kAttrReadOnly)) : (attrs | kAttrReadOnly);
    if (wanted != attrs && !SetFileAttributesW(p.c_str(), wanted)) throw VfsError{host_errno(GetLastError()), rel};
#else
    (void)mode;
#endif
  }

  std::optional<VStat> lstat(const std::string& rel) override {
    if (policy_ && policy_->hidden(rel)) return std::nullopt;
    std::filesystem::path p = host(rel);
#ifdef _WIN32
    HANDLE h = CreateFileW(p.c_str(), FILE_READ_ATTRIBUTES, FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE, nullptr,
                           OPEN_EXISTING, FILE_FLAG_OPEN_REPARSE_POINT | FILE_FLAG_BACKUP_SEMANTICS, nullptr);
    if (h == INVALID_HANDLE_VALUE) return std::nullopt;
    BY_HANDLE_FILE_INFORMATION info;
    const bool known = GetFileInformationByHandle(h, &info);
    CloseHandle(h);
    if (!known) return std::nullopt;
    const DWORD attrs = info.dwFileAttributes;
    // Junctions and symbolic links created on the host are never traversed.
    if (attrs & kAttrReparse) throw VfsError{kEACCES, rel};
    VStat v;
    v.uid = v.gid = owner_uid();
    v.mtime = host_mtime(info);
    v.ino = host_file_index(info);
    if (attrs & FILE_ATTRIBUTE_DIRECTORY) {
      v.type = NodeType::kDirectory;
      v.mode = kIfDir | (read_only_ ? 0755 : 0771);
      v.nlink = 2;
    } else if (auto node = (attrs & kAttrSystem) ? host_node(p) : std::nullopt) {
      v.type = node->type;
      if (node->type == NodeType::kSymlink) {
        v.mode = kIfLnk | 0777;
        v.size = node->data.size();
      } else {
        v.mode = (node->type == NodeType::kSocket ? kIfSock : kIfFifo) | 0660;
      }
    } else {
      v.type = NodeType::kFile;
      v.mode = kIfReg | (read_only_ ? 0644 : 0660);
      // chmod a-w: the host's read-only attribute (see chmod).
      if (!read_only_ && (attrs & kAttrReadOnly)) v.mode &= ~0222u;
      v.size = (uint64_t(info.nFileSizeHigh) << 32) | info.nFileSizeLow;
    }
    return v;
#else
    return std::nullopt;
#endif
  }
  std::string readlink(const std::string& rel) override {
    auto st = lstat(rel);
    if (!st) throw VfsError{kENOENT, rel};
    if (st->type != NodeType::kSymlink) throw VfsError{kEINVAL, rel};
    return node_of(rel).data;
  }
  std::string node_data(const std::string& rel) override {
    auto st = lstat(rel);
    if (!st) throw VfsError{kENOENT, rel};
    if (st->type != NodeType::kSocket && st->type != NodeType::kFifo) throw VfsError{kEINVAL, rel};
    return node_of(rel).data;
  }
  std::vector<std::string> list(const std::string& rel) override {
    auto st = lstat(rel);
    if (!st) throw VfsError{kENOENT, rel};
    if (st->type != NodeType::kDirectory) throw VfsError{kENOTDIR, rel};
    std::vector<std::string> out;
    std::error_code ec;
    for (const auto& e : std::filesystem::directory_iterator(host(rel), ec)) {
      std::string name = path_utf8(e.path().filename());
      if (name.starts_with("%%")) continue;  // the hidden directory of unlinked open files
      name = decode_host_name(name);
      if (policy_ && policy_->hidden(rel + "/" + name)) continue;
      out.push_back(std::move(name));
    }
    return out;
  }
  std::unique_ptr<OpenFile> open(const std::string& rel, int32_t flags, uint32_t mode) override {
    int32_t acc = flags & kO_ACCMODE;
    bool want_write = acc == kO_WRONLY || acc == kO_RDWR || (flags & (kO_TRUNC | kO_CREAT));
    if (want_write && read_only_) throw VfsError{kEROFS, rel};
    auto st = lstat(rel);
    if (st && (flags & kO_CREAT) && (flags & kO_EXCL)) throw VfsError{kEEXIST, rel};
    if (!st && !(flags & kO_CREAT)) throw VfsError{kENOENT, rel};
    if (st && st->type == NodeType::kSymlink) throw VfsError{kELOOP, rel};  // the Vfs follows links
    // A socket cannot be opened (connect to it); FIFOs are opened by the Vfs.
    if (st && (st->type == NodeType::kSocket || st->type == NodeType::kFifo)) throw VfsError{kENXIO, rel};
    if (st && st->type == NodeType::kDirectory) {
      if (acc != kO_RDONLY) throw VfsError{kEISDIR, rel};
      VStat dir = *st;
      return std::make_unique<ImageFile>(std::make_shared<const std::vector<uint8_t>>(), dir);
    }
    if (flags & kO_DIRECTORY) throw VfsError{kENOTDIR, rel};
    if (!st) check_parent(rel);
#ifdef _WIN32
    DWORD access = acc == kO_RDONLY ? GENERIC_READ : acc == kO_WRONLY ? GENERIC_WRITE : GENERIC_READ | GENERIC_WRITE;
    DWORD disposition = (flags & kO_CREAT) ? ((flags & kO_EXCL) ? CREATE_NEW : (flags & kO_TRUNC) ? CREATE_ALWAYS : OPEN_ALWAYS)
                                           : ((flags & kO_TRUNC) ? TRUNCATE_EXISTING : OPEN_EXISTING);
    HANDLE h = CreateFileW(host(rel).wstring().c_str(), access, FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE,
                           nullptr, disposition, FILE_ATTRIBUTE_NORMAL | FILE_FLAG_OPEN_REPARSE_POINT, nullptr);
    if (h == INVALID_HANDLE_VALUE) {
      DWORD e = GetLastError();
      throw VfsError{e == ERROR_FILE_EXISTS ? kEEXIST : e == ERROR_ACCESS_DENIED ? kEACCES : kENOENT, rel};
    }
    return std::make_unique<HostFile>(h, acc != kO_WRONLY, acc != kO_RDONLY);
#else
    (void)mode;
    throw VfsError{kEIO, rel};
#endif
  }
  void mkdir(const std::string& rel, uint32_t) override {
    if (read_only_) throw VfsError{kEROFS, rel};
    if (lstat(rel)) throw VfsError{kEEXIST, rel};
    check_parent(rel);
    std::error_code ec;
    if (!std::filesystem::create_directory(host(rel), ec)) throw VfsError{kEIO, rel};
  }
  void remove(const std::string& rel, bool directory) override {
    if (read_only_) throw VfsError{kEROFS, rel};
    if (rel == "/") throw VfsError{kEACCES, rel};
    auto st = lstat(rel);
    if (!st) throw VfsError{kENOENT, rel};
    if (directory && st->type != NodeType::kDirectory) throw VfsError{kENOTDIR, rel};
    if (!directory && st->type == NodeType::kDirectory) throw VfsError{kEISDIR, rel};
    std::error_code ec;
    if (directory && !std::filesystem::is_empty(host(rel), ec)) throw VfsError{kENOTEMPTY, rel};
#ifdef _WIN32
    if (!directory) return host_unlink(host(rel), root_ / kTrashName, rel);
#endif
    if (!std::filesystem::remove(host(rel), ec)) throw VfsError{kEIO, rel};
  }
  void rename(const std::string& from, const std::string& to) override {
    if (read_only_) throw VfsError{kEROFS, from};
    auto src = lstat(from);
    if (!src) throw VfsError{kENOENT, from};
    check_parent(to);
    if (from == to) return;
    if (from == "/" || to == "/") throw VfsError{kEBUSY, from};  // the area itself
    if (policy_ && policy_->pinned(from)) throw VfsError{kEACCES, from};
    if (to.starts_with(from + "/")) throw VfsError{kEINVAL, to};  // into itself
    bool dir = src->type == NodeType::kDirectory;
    std::error_code ec;
    auto dst = lstat(to);
#ifdef _WIN32
    if (dst && same_host_file(host(from), host(to))) dst.reset();  // a change of case only
#endif
    if (dst) {
      bool dst_dir = dst->type == NodeType::kDirectory;
      if (dir && !dst_dir) throw VfsError{kENOTDIR, to};
      if (!dir && dst_dir) throw VfsError{kEISDIR, to};
      if (dir) {  // an empty directory is replaced, as on Linux (NTFS cannot replace one)
        if (!std::filesystem::is_empty(host(to), ec)) throw VfsError{kENOTEMPTY, to};
        if (!std::filesystem::remove(host(to), ec)) throw VfsError{kEIO, to};
        dst.reset();
      }
    }
#ifdef _WIN32
    host_rename(host(from), host(to), dst.has_value(), root_ / kTrashName, from);
#else
    std::filesystem::rename(host(from), host(to), ec);
    if (ec) throw VfsError{kEIO, from};
#endif
  }
  void set_mtime(const std::string& rel, int64_t seconds) override {
    if (read_only_) throw VfsError{kEROFS, rel};
    if (!lstat(rel)) throw VfsError{kENOENT, rel};
    std::error_code ec;
    auto t = std::chrono::clock_cast<std::filesystem::file_time_type::clock>(
        std::chrono::system_clock::time_point(std::chrono::seconds(seconds)));
    std::filesystem::last_write_time(host(rel), t, ec);
  }
  // Extended attributes: an NTFS alternate data stream per attribute ("aa.xattr." and the name
  // in hex: a stream name cannot hold every byte an attribute name can), on files and
  // directories alike, kept with them as ext4 keeps them. Like ext4 for an application: user.*
  // only (trusted.* and security.*: EPERM; other namespaces: EOPNOTSUPP), values of 64 KiB at
  // most (XATTR_SIZE_MAX).
  std::vector<uint8_t> getxattr(const std::string& rel, const std::string& name) override {
    if (!lstat(rel)) throw VfsError{kENOENT, rel};
    std::vector<uint8_t> value;
#ifdef _WIN32
    std::wstring stream = host(rel).wstring() + L":" + xattr_stream(name);
    HANDLE h = CreateFileW(stream.c_str(), GENERIC_READ, FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE,
                           nullptr, OPEN_EXISTING, FILE_FLAG_BACKUP_SEMANTICS, nullptr);
    if (h == INVALID_HANDLE_VALUE) throw VfsError{kENODATA, rel};
    LARGE_INTEGER size{};
    GetFileSizeEx(h, &size);
    value.resize(size_t(std::min<LONGLONG>(size.QuadPart, 65536)));
    DWORD got = 0;
    bool ok = value.empty() || ReadFile(h, value.data(), DWORD(value.size()), &got, nullptr);
    CloseHandle(h);
    if (!ok) throw VfsError{kEIO, rel};
    value.resize(got);
#else
    throw VfsError{kENODATA, rel};
#endif
    return value;
  }
  void setxattr(const std::string& rel, const std::string& name, std::span<const uint8_t> value, int flags) override {
    check_xattr_name(rel, name);
    if (read_only_) throw VfsError{kEROFS, rel};
    if (!lstat(rel)) throw VfsError{kENOENT, rel};
    if (value.size() > 65536) throw VfsError{kE2BIG, rel};
#ifdef _WIN32
    std::wstring stream = host(rel).wstring() + L":" + xattr_stream(name);
    bool exists = GetFileAttributesW(stream.c_str()) != INVALID_FILE_ATTRIBUTES;
    if ((flags & 1) && exists) throw VfsError{kEEXIST, rel};
    if ((flags & 2) && !exists) throw VfsError{kENODATA, rel};
    HANDLE h = CreateFileW(stream.c_str(), GENERIC_WRITE, FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE,
                           nullptr, CREATE_ALWAYS, FILE_FLAG_BACKUP_SEMANTICS, nullptr);
    if (h == INVALID_HANDLE_VALUE) throw VfsError{host_errno(GetLastError()), rel};
    DWORD done = 0;
    bool ok = value.empty() || (WriteFile(h, value.data(), DWORD(value.size()), &done, nullptr) && done == value.size());
    CloseHandle(h);
    if (!ok) throw VfsError{kENOSPC, rel};
#else
    (void)value;
    (void)flags;
    throw VfsError{kEOPNOTSUPP, rel};
#endif
  }
  std::vector<std::string> listxattr(const std::string& rel) override {
    if (!lstat(rel)) throw VfsError{kENOENT, rel};
    std::vector<std::string> names;
#ifdef _WIN32
    WIN32_FIND_STREAM_DATA data;
    HANDLE f = FindFirstStreamW(host(rel).c_str(), FindStreamInfoStandard, &data, 0);
    if (f == INVALID_HANDLE_VALUE) return names;
    do {
      std::wstring s = data.cStreamName;  // ":aa.xattr.<hex>:$DATA"
      const std::wstring prefix = L":aa.xattr.", suffix = L":$DATA";
      if (s.size() > prefix.size() + suffix.size() && s.compare(0, prefix.size(), prefix) == 0) {
        std::wstring hex = s.substr(prefix.size(), s.size() - prefix.size() - suffix.size());
        std::string name;
        for (size_t i = 0; i + 1 < hex.size(); i += 2) {
          name.push_back(char(std::stoi(std::string(hex.begin() + long(i), hex.begin() + long(i) + 2), nullptr, 16)));
        }
        names.push_back(name);
      }
    } while (FindNextStreamW(f, &data));
    FindClose(f);
#endif
    return names;
  }
  void removexattr(const std::string& rel, const std::string& name) override {
    check_xattr_name(rel, name);
    if (read_only_) throw VfsError{kEROFS, rel};
    if (!lstat(rel)) throw VfsError{kENOENT, rel};
#ifdef _WIN32
    std::wstring stream = host(rel).wstring() + L":" + xattr_stream(name);
    if (!DeleteFileW(stream.c_str())) throw VfsError{kENODATA, rel};
#else
    throw VfsError{kENODATA, rel};
#endif
  }

  void mknod(const std::string& rel, NodeType type, const std::string& data) override {
    if (read_only_) throw VfsError{kEROFS, rel};
    const NodeMarker* marker = nullptr;
    for (const NodeMarker& m : kNodeMarkers) {
      if (m.type == type) marker = &m;
    }
    if (!marker || data.empty()) throw VfsError{kEINVAL, rel};
#ifdef _WIN32
    std::filesystem::path p = host(rel);
    HANDLE h = CreateFileW(p.c_str(), GENERIC_WRITE, 0, nullptr, CREATE_NEW,
                           FILE_ATTRIBUTE_SYSTEM | FILE_FLAG_OPEN_REPARSE_POINT, nullptr);
    if (h == INVALID_HANDLE_VALUE) {
      DWORD e = GetLastError();
      throw VfsError{e == ERROR_FILE_EXISTS ? kEEXIST : host_errno(e), rel};
    }
    std::string content = std::string(marker->magic) + data;
    DWORD done = 0;
    bool ok = WriteFile(h, content.data(), DWORD(content.size()), &done, nullptr) && done == content.size();
    CloseHandle(h);
    if (!ok) {
      DeleteFileW(p.c_str());
      throw VfsError{kENOSPC, rel};
    }
#else
    throw VfsError{kEIO, rel};
#endif
  }

 private:
  HostNode node_of(const std::string& rel) const {
    auto node = host_node(host(rel));
    if (!node) throw VfsError{kENOENT, rel};  // replaced in between
    return *node;
  }
  static std::wstring xattr_stream(const std::string& name) {
    static const char kHex[] = "0123456789abcdef";
    std::wstring s = L"aa.xattr.";
    for (unsigned char c : name) {
      s.push_back(wchar_t(kHex[c >> 4]));
      s.push_back(wchar_t(kHex[c & 15]));
    }
    return s;
  }
  static void check_xattr_name(const std::string& rel, const std::string& name) {
    if (name.empty() || name.size() > 255) throw VfsError{kERANGE, rel};
    if (name.rfind("user.", 0) == 0) return;
    if (name.rfind("trusted.", 0) == 0 || name.rfind("security.", 0) == 0) throw VfsError{kEPERM, rel};
    throw VfsError{kEOPNOTSUPP, rel};
  }
  std::filesystem::path host(const std::string& rel) const {
    if (policy_ && policy_->hidden(rel)) throw VfsError{kENOENT, rel};
    std::filesystem::path p = root_;
    for (const auto& c : components(rel)) {
      if (c == "." || c == "..") throw VfsError{kEINVAL, rel};  // normalised paths only
      if (c.size() > kMaxName) throw VfsError{kENAMETOOLONG, rel};
      p /= path_from_utf8(encode_host_name(c));
    }
    return p;
  }
  void check_parent(const std::string& rel) {
    size_t slash = rel.find_last_of('/');
    std::string parent = slash == 0 ? "/" : rel.substr(0, slash);
    auto st = lstat(parent);
    if (!st) throw VfsError{kENOENT, rel};
    if (st->type != NodeType::kDirectory) throw VfsError{kENOTDIR, rel};
  }
  std::filesystem::path root_;
  bool read_only_;
  std::optional<AppStoragePolicy> policy_;
};

// Moves what `from` holds into `to`, directory by directory; what `to` already has stays where it is.
void merge_host_directory(const std::filesystem::path& from, const std::filesystem::path& to) {
  std::error_code ec;
  std::vector<std::filesystem::path> entries;
  for (const auto& e : std::filesystem::directory_iterator(from, ec)) entries.push_back(e.path());
  for (const auto& e : entries) {
    if (path_utf8(e.filename()).starts_with("%%")) continue;  // unlinked files still open
    std::filesystem::path dest = to / e.filename();
    if (!std::filesystem::exists(std::filesystem::symlink_status(dest, ec))) {
      std::filesystem::rename(e, dest, ec);
    } else if (std::filesystem::is_directory(std::filesystem::symlink_status(e, ec)) && !(host_attributes(e) & kAttrReparse) &&
               std::filesystem::is_directory(std::filesystem::symlink_status(dest, ec)) &&
               !(host_attributes(dest) & kAttrReparse)) {
      merge_host_directory(e, dest);
    }
  }
  std::filesystem::remove(from, ec);  // only when nothing is left in it
}

// Deletes `p` and what it holds, a link or a junction without what it leads to. False when something stays.
bool remove_host_tree(const std::filesystem::path& p) {
  std::error_code ec;
  const std::filesystem::file_status status = std::filesystem::symlink_status(p, ec);
  if (!std::filesystem::exists(status)) return true;
  const uint32_t attrs = host_attributes(p);
  if (std::filesystem::is_directory(status) && !(attrs & kAttrReparse)) {
    std::vector<std::filesystem::path> entries;
    for (const auto& e : std::filesystem::directory_iterator(p, ec)) entries.push_back(e.path());
    bool empty = true;
    for (const auto& e : entries) empty &= remove_host_tree(e);
    if (!empty) return false;
  }
#ifdef _WIN32
  if (attrs & kAttrReadOnly) SetFileAttributesW(p.c_str(), attrs & ~DWORD(kAttrReadOnly));
#endif
  std::filesystem::remove(p, ec);
  return !std::filesystem::exists(std::filesystem::symlink_status(p, ec));
}

// --- /dev -------------------------------------------------------------------------------

class DevFile final : public OpenFile {
 public:
  explicit DevFile(std::string name) : name_(std::move(name)) {}
  VStat stat() override {
    VStat v;
    v.type = NodeType::kCharDevice;
    v.mode = kIfChr | 0666;
    v.ino = std::hash<std::string>{}(name_);
    return v;
  }
  size_t read(uint64_t, std::span<uint8_t> out) override {
    if (name_ == "null") return 0;
    if (name_ == "zero") {
      std::memset(out.data(), 0, out.size());
      return out.size();
    }
    // random / urandom: the operating system's cryptographic generator.
    for (size_t i = 0; i < out.size();) {
      unsigned int r = 0;
      if (rand_s(&r) != 0) throw VfsError{kEIO, "urandom"};
      for (int k = 0; k < 4 && i < out.size(); ++k, ++i) out[i] = uint8_t(r >> (8 * k));
    }
    return out.size();
  }
  size_t write(uint64_t, std::span<const uint8_t> data) override { return data.size(); }
  void truncate(uint64_t) override {}
  bool seekable() const override { return false; }

 private:
  std::string name_;
};

class DevMount final : public Mount {
 public:
  std::optional<VStat> lstat(const std::string& rel) override {
    if (rel == "/") {
      VStat v;
      v.type = NodeType::kDirectory;
      v.mode = kIfDir | 0755;
      v.nlink = 2;
      return v;
    }
    std::string name = rel.substr(1);
    if (!known(name)) return std::nullopt;
    return DevFile(name).stat();
  }
  std::string readlink(const std::string& rel) override { throw VfsError{lstat(rel) ? kEINVAL : kENOENT, rel}; }
  std::vector<std::string> list(const std::string& rel) override {
    if (rel != "/") throw VfsError{kENOTDIR, rel};
    return {"null", "zero", "random", "urandom"};
  }
  std::unique_ptr<OpenFile> open(const std::string& rel, int32_t flags, uint32_t) override {
    std::string name = rel.substr(1);
    if (!known(name)) throw VfsError{(flags & kO_CREAT) ? kEACCES : kENOENT, rel};
    return std::make_unique<DevFile>(name);
  }

 private:
  static bool known(const std::string& n) { return n == "null" || n == "zero" || n == "random" || n == "urandom"; }
};

// Executable too: a compiler maps its code twice, once to write it, once to run it.
HANDLE new_section(uint64_t size, DWORD kind = SEC_COMMIT) {
  return CreateFileMappingW(INVALID_HANDLE_VALUE, nullptr, PAGE_EXECUTE_READWRITE | kind, DWORD(size >> 32), DWORD(size), nullptr);
}

// Shared memory: a section of the paging file. One view of it, kept, serves read and write;
// mmap maps the section itself (its own views), so every mapping, in this process or another
// that received the section, sees the same bytes. The size of ashmem's is fixed: ftruncate only
// changes what read and fstat see of it. A memfd grows with ftruncate and write: its section reserves
// kReserved bytes, whose pages are committed when the file reaches them; past that, a larger one takes
// its place unless it was already mapped or sent.
class SharedMemoryFile final : public OpenFile {
 public:
  SharedMemoryFile(HANDLE section, uint64_t size, int32_t prot_mask)
      : section_(section), size_(size), capacity_(size), mask_(prot_mask), grows_(!section) {}
  ~SharedMemoryFile() override {
    if (view_) UnmapViewOfFile(view_);
    if (section_) CloseHandle(section_);
  }
  VStat stat() override {
    VStat v;
    v.type = NodeType::kFile;
    v.mode = kIfReg | 0600;
    v.size = size_;
    v.ino = reinterpret_cast<uintptr_t>(this);
    return v;
  }
  size_t read(uint64_t offset, std::span<uint8_t> out) override {
    std::lock_guard<std::mutex> guard(lock_);
    if (offset >= size_ || !view()) return 0;
    size_t n = size_t(std::min<uint64_t>(out.size(), size_ - offset));
    std::memcpy(out.data(), static_cast<const uint8_t*>(view_) + offset, n);
    return n;
  }
  size_t write(uint64_t offset, std::span<const uint8_t> data) override {
    std::lock_guard<std::mutex> guard(lock_);
    if (!(mask_ & 2)) throw VfsError{kEPERM, "write"};
    if (data.empty()) return 0;
    if (grows_ && offset <= UINT64_MAX - data.size() && offset + data.size() > size_) grow(offset + data.size());
    if (offset >= size_ || !view()) throw VfsError{kENOSPC, "write"};
    size_t n = size_t(std::min<uint64_t>(data.size(), size_ - offset));
    std::memcpy(static_cast<uint8_t*>(view_) + offset, data.data(), n);
    return n;
  }
  void truncate(uint64_t size) override {
    std::lock_guard<std::mutex> guard(lock_);
    if (grows_ && size > size_) return grow(size);
    if (size > capacity_) throw VfsError{kEINVAL, "ftruncate"};
    // What is cut off reads as zeros if the file grows again.
    if (grows_ && size < size_ && view()) std::memset(static_cast<uint8_t*>(view_) + size, 0, size_t(size_ - size));
    size_ = size;
  }
  void* host_section() const override {
    std::lock_guard<std::mutex> guard(lock_);
    given_ = given_ || section_;
    return section_;
  }
  int32_t prot_mask() const override { return mask_; }
  bool set_prot_mask(int32_t mask) override {
    if (mask & ~mask_) return false;  // ashmem: protections are only removed
    mask_ = mask;
    return true;
  }

 private:
  static constexpr uint64_t kReserved = 256u << 20, kPage = 4096;

  void* view() {
    if (!view_ && section_) view_ = MapViewOfFile(section_, FILE_MAP_ALL_ACCESS, 0, 0, 0);
    return view_;
  }
  void grow(uint64_t size) {
    if (size > uint64_t(INT64_MAX) - kReserved) throw VfsError{kEFBIG, "memfd"};
    const uint64_t pages = (size + kPage - 1) / kPage * kPage;
    if (pages > capacity_) {
      if (section_ && given_) throw VfsError{kENOSPC, "memfd"};
      const uint64_t capacity = std::max(section_ ? capacity_ * 2 : kReserved, pages);
      const HANDLE larger = new_section(capacity, SEC_RESERVE);
      void* const to = larger ? MapViewOfFile(larger, FILE_MAP_ALL_ACCESS, 0, 0, 0) : nullptr;
      if (!to || (committed_ && !VirtualAlloc(to, size_t(committed_), MEM_COMMIT, PAGE_READWRITE))) {
        if (to) UnmapViewOfFile(to);
        if (larger) CloseHandle(larger);
        throw VfsError{kENOSPC, "memfd"};
      }
      if (committed_) std::memcpy(to, view_, size_t(committed_));
      if (view_) UnmapViewOfFile(view_);
      if (section_) CloseHandle(section_);
      section_ = larger, view_ = to, capacity_ = capacity;
    }
    if (pages > committed_) {
      if (!VirtualAlloc(static_cast<uint8_t*>(view_) + committed_, size_t(pages - committed_), MEM_COMMIT, PAGE_READWRITE)) {
        throw VfsError{kENOSPC, "memfd"};
      }
      committed_ = pages;
    }
    size_ = size;
  }

  mutable std::mutex lock_;
  HANDLE section_;
  uint64_t size_, capacity_, committed_ = 0;  // `committed_`: of a file that grows
  int32_t mask_;
  const bool grows_;
  mutable bool given_ = false;  // others may hold the section
  void* view_ = nullptr;
};

}  // namespace

std::shared_ptr<OpenFile> wrap_host_handle(void* handle, bool readable, bool writable) {
  return std::make_shared<HostFile>(handle, readable, writable);
}

std::shared_ptr<OpenFile> shared_memory(uint64_t size) {
  HANDLE section = nullptr;
  if (size > 0) {
    section = new_section(size);
    if (!section) throw VfsError{kENOMEM, "shared memory"};
  }
  return std::make_shared<SharedMemoryFile>(section, size, 7);
}

std::shared_ptr<OpenFile> wrap_shared_memory(void* section, uint64_t size, int32_t prot_mask) {
  return std::make_shared<SharedMemoryFile>(static_cast<HANDLE>(section), size, prot_mask);
}

// --- Host name encoding --------------------------------------------------------------------

std::string encode_host_name(std::string_view name) {
  static const char* hex = "0123456789ABCDEF";
  std::string out;
  for (size_t i = 0; i < name.size(); ++i) {
    unsigned char c = static_cast<unsigned char>(name[i]);
    bool trailing = i + 1 == name.size() && (c == '.' || c == ' ');
    bool bad = c < 0x20 || c == '%' || std::strchr("<>:\"\\|?*", c) != nullptr || trailing;
    if (i == 0 && reserved_device_name(name)) bad = true;
    if (bad) {
      out += '%';
      out += hex[c >> 4];
      out += hex[c & 15];
    } else {
      out += char(c);
    }
  }
  return out;
}

std::string decode_host_name(std::string_view name) {
  std::string out;
  auto val = [](char c) -> int {
    if (c >= '0' && c <= '9') return c - '0';
    if (c >= 'A' && c <= 'F') return c - 'A' + 10;
    if (c >= 'a' && c <= 'f') return c - 'a' + 10;
    return -1;
  };
  for (size_t i = 0; i < name.size(); ++i) {
    if (name[i] == '%' && i + 2 < name.size() && val(name[i + 1]) >= 0 && val(name[i + 2]) >= 0) {
      out += char(val(name[i + 1]) * 16 + val(name[i + 2]));
      i += 2;
    } else {
      out += name[i];
    }
  }
  return out;
}

std::unique_ptr<Mount> image_mount(std::shared_ptr<image::FileSystem> fs, std::string root) {
  return std::make_unique<ImageMount>(std::move(fs), std::move(root));
}
std::unique_ptr<Mount> apex_mount(std::shared_ptr<image::SystemImage> system, std::shared_ptr<const image::ApexCache> cache) {
  return std::make_unique<ApexMount>(std::move(system), std::move(cache));
}
std::unique_ptr<Mount> alias_mount(std::shared_ptr<image::FileSystem> fs, const std::map<std::string, std::string>& files) {
  std::map<std::string, std::string> present;
  for (const auto& [name, target] : files) {
    if (name.empty() || name.size() > kMaxName || name.find('/') != std::string::npos) continue;
    try {
      auto st = fs->stat(target, false);
      if (st && st->type == image::FileType::kRegular) present[name] = target;
    } catch (const FormatError&) {
      continue;  // unreadable entry: left out, as a missing one
    }
  }
  return std::make_unique<AliasMount>(std::move(fs), std::move(present));
}
std::unique_ptr<Mount> memory_mount(std::map<std::string, std::shared_ptr<const std::vector<uint8_t>>> files) {
  for (auto it = files.begin(); it != files.end();) {
    const std::string& name = it->first;
    bool bad = name.empty() || name == "." || name == ".." || name.size() > kMaxName ||
               name.find_first_of(std::string_view("/\0", 2)) != std::string::npos || !it->second;
    it = bad ? files.erase(it) : std::next(it);
  }
  return std::make_unique<MemoryMount>(std::move(files));
}
std::unique_ptr<Mount> host_files_mount(std::map<std::string, std::filesystem::path> files) {
  return std::make_unique<HostFilesMount>(std::move(files));
}
std::unique_ptr<Mount> host_mount(const std::filesystem::path& dir, bool read_only) {
  return std::make_unique<HostMount>(dir, read_only);
}
void use_posix_file_semantics(bool enabled) { g_posix_semantics = enabled; }
std::unique_ptr<Mount> dev_mount() { return std::make_unique<DevMount>(); }

// --- Vfs ---------------------------------------------------------------------------------------

void Vfs::mount(const std::string& prefix, std::unique_ptr<Mount> m) {
  std::string key = normalize(prefix);
  std::unique_lock<std::shared_mutex> guard(mounts_lock_);
  std::unique_ptr<Mount>& there = mounts_[key];
  if (there) replaced_.push_back(std::move(there));
  there = std::move(m);
}

bool Vfs::mount_package_data(const std::string& package) {
  if (packages_root_.empty() || package.empty() || package.size() > 255) return false;
  for (char c : package) {
    if (!std::isalnum(static_cast<unsigned char>(c)) && c != '.' && c != '_') return false;
  }
  {
    std::shared_lock<std::shared_mutex> guard(mounts_lock_);
    if (mounts_.count("/data/user/0/" + package)) return true;
  }
  std::filesystem::path dir = packages_root_ / encode_host_name(package);
  mount("/data/data/" + package, host_mount(dir / "data", false));
  mount("/data/user/0/" + package, host_mount(dir / "data", false));
  mount("/data/user_de/0/" + package, host_mount(dir / "data_de", false));
  return true;
}

std::string Vfs::normalize(std::string_view path, std::string_view cwd) {
  if (path.find('\0') != std::string_view::npos) throw VfsError{kEINVAL, "NUL dans un chemin"};
  if (path.size() > kMaxPath) throw VfsError{kENAMETOOLONG, std::string(path.substr(0, 64))};
  std::string full = !path.empty() && path[0] == '/' ? std::string(path) : std::string(cwd) + "/" + std::string(path);
  std::vector<std::string> out;
  for (auto& c : components(full)) {
    if (c == ".") continue;
    if (c == "..") {
      if (!out.empty()) out.pop_back();
      continue;
    }
    if (c.size() > kMaxName) throw VfsError{kENAMETOOLONG, c};
    out.push_back(std::move(c));
  }
  std::string s;
  for (const auto& c : out) s += "/" + c;
  return s.empty() ? "/" : s;
}

Vfs::Located Vfs::locate(const std::string& p) {
  Mount* best = nullptr;
  size_t best_len = 0;
  std::string prefix;
  std::shared_lock<std::shared_mutex> guard(mounts_lock_);
  for (auto& [pre, m] : mounts_) {
    bool match = pre == "/" || p == pre || (p.size() > pre.size() && p.compare(0, pre.size(), pre) == 0 && p[pre.size()] == '/');
    if (match && (best == nullptr || pre.size() > best_len)) {
      best = m.get();
      best_len = pre.size();
      prefix = pre;
    }
  }
  if (!best) throw VfsError{kENOENT, p};
  std::string rel = prefix == "/" ? p : p.substr(prefix.size());
  if (rel.empty()) rel = "/";
  return {best, rel};
}

std::string Vfs::resolve(std::string_view path, bool follow_last) {
  std::string p = normalize(path);
  for (int links = 0; links <= kMaxSymlinks; ++links) {
    auto parts = components(p);
    std::string cur;
    bool restarted = false;
    for (size_t i = 0; i < parts.size(); ++i) {
      std::string cand = cur + "/" + parts[i];
      bool last = i + 1 == parts.size();
      if (!last || follow_last) {
        Located l = locate(cand);
        auto st = l.mount->lstat(l.rel);
        if (st && st->type == NodeType::kSymlink) {
          std::string target = l.mount->readlink(l.rel);
          if (last && l.mount->descriptor(l.rel) && (target[0] != '/' || target.ends_with(" (deleted)"))) return cand;
          std::string rest;
          for (size_t k = i + 1; k < parts.size(); ++k) rest += "/" + parts[k];
          p = normalize(target[0] == '/' ? target + rest : (cur.empty() ? "" : cur) + "/" + target + rest);
          restarted = true;
          break;
        }
      }
      cur = cand;
    }
    if (!restarted) return cur.empty() ? "/" : cur;
  }
  throw VfsError{kELOOP, std::string(path)};
}

bool Vfs::mount_ancestor(const std::string& p) const {
  std::shared_lock<std::shared_mutex> guard(mounts_lock_);
  for (const auto& [pre, m] : mounts_) {
    if (pre != "/" && pre.size() > p.size() && pre.compare(0, p.size(), p) == 0 && (p == "/" || pre[p.size()] == '/')) {
      return true;
    }
  }
  return false;
}

std::optional<int32_t> Vfs::descriptor_link(const std::string& p) {
  if (!p.starts_with("/proc/")) return std::nullopt;
  Located l = locate(p);
  return l.mount->descriptor(l.rel);
}

VStat Vfs::stat(std::string_view path, bool follow) {
  std::string p = resolve(path, follow);
  if (follow) {
    if (const std::optional<int32_t> fd = descriptor_link(p)) return fstat(*fd);
  }
  Located l = locate(p);
  auto st = l.mount->lstat(l.rel);
  if (!st) {
    if (!mount_ancestor(p)) throw VfsError{kENOENT, p};
    // Parent directories of mount points exist, as on a real system.
    VStat dir;
    dir.type = NodeType::kDirectory;
    dir.mode = kIfDir | 0755;
    dir.nlink = 2;
    dir.mtime = kImageTime;
    dir.ino = std::hash<std::string>{}(p);
    return dir;
  }
  return *st;
}

bool Vfs::exists(std::string_view path) {
  try {
    stat(path);
    return true;
  } catch (const VfsError&) {
    return false;
  }
}

std::string Vfs::readlink(std::string_view path) {
  std::string p = resolve(path, false);
  Located l = locate(p);
  return l.mount->readlink(l.rel);
}

std::vector<std::string> Vfs::list(std::string_view path) {
  std::string p = resolve(path);
  Located l = locate(p);
  std::vector<std::string> out;
  try {
    out = l.mount->list(l.rel);
  } catch (const VfsError& e) {
    if (e.err != kENOENT || !mount_ancestor(p)) throw;
  }
  // Mount points appear in their parent directory.
  std::shared_lock<std::shared_mutex> guard(mounts_lock_);
  for (const auto& [pre, m] : mounts_) {
    if (pre == "/" || pre == p) continue;
    size_t slash = pre.find_last_of('/');
    std::string parent = slash == 0 ? "/" : pre.substr(0, slash);
    std::string name = pre.substr(slash + 1);
    if (parent == p && std::find(out.begin(), out.end(), name) == out.end()) out.push_back(name);
  }
  std::sort(out.begin(), out.end());
  return out;
}

template <class F>
auto Vfs::refusing(const std::string& p, bool creates, F f) {
  try {
    return f();
  } catch (const VfsError& e) {
    if (e.err != kEROFS) throw;
    const size_t slash = p.find_last_of('/');
    if (!exists(!creates ? p : slash == 0 ? "/" : p.substr(0, slash))) throw VfsError{kENOENT, p};
    if (p.starts_with("/data/") || p.starts_with("/proc/") || p.starts_with("/sys/")) throw VfsError{kEACCES, p};
    throw;
  }
}

void Vfs::mkdir(std::string_view path, uint32_t mode) {
  std::string p = resolve(path, false);
  Located l = locate(p);
  if (l.rel == "/" || mount_ancestor(p)) throw VfsError{kEEXIST, p};
  refusing(p, true, [&] { l.mount->mkdir(l.rel, mode); });
  notify(p, kInCreate, true);
}

// fsnotify_link_count (IN_ATTRIB, the inode's own watches only), fsnotify_unlink
// and, the inode's last link gone, fsnotify_inoderemove: IN_DELETE_SELF and IN_IGNORED.
void Vfs::unlink(std::string_view path) {
  std::string p = resolve(path, false);
  Located l = locate(p);
  refusing(p, false, [&] { l.mount->remove(l.rel, false); });
  for (auto& w : watchers()) {
    w->event(p, kInAttrib, 0, false, true);
    w->event(p, kInDelete, 0, false);
    w->removed(p);
  }
}

void Vfs::rmdir(std::string_view path) {
  std::string p = resolve(path, false);
  Located l = locate(p);
  if (l.rel == "/") throw VfsError{kEACCES, p};
  refusing(p, false, [&] { l.mount->remove(l.rel, true); });
  for (auto& w : watchers()) w->removed(p);
  notify(p, kInDelete, true);
}

// fsnotify_move: IN_MOVED_FROM and IN_MOVED_TO sharing a cookie, IN_MOVE_SELF
// for the moved inode's watches, which follow it. Open descriptors keep
// naming their file by its new path.
void Vfs::rename(std::string_view from, std::string_view to) {
  std::string a = resolve(from, false), b = resolve(to, false);
  Located la = locate(a), lb = locate(b);
  if (la.mount != lb.mount) throw VfsError{kEXDEV, a};
  refusing(a, false, [&] { la.mount->rename(la.rel, lb.rel); });
  if (a == b) return;
  for (auto& [fd, e] : fds_) {
    if (e->path == a) {
      e->path = b;
    } else if (e->path.size() > a.size() && e->path.compare(0, a.size(), a) == 0 && e->path[a.size()] == '/') {
      e->path = b + e->path.substr(a.size());
    }
  }
  auto watching = watchers();
  if (watching.empty()) return;
  bool dir = is_directory(b);
  uint32_t cookie = ++next_cookie_;
  if (cookie == 0) cookie = ++next_cookie_;
  for (auto& w : watching) {
    w->event(a, kInMovedFrom, cookie, dir);
    w->event(b, kInMovedTo, cookie, dir);
    w->event(a, kInMoveSelf, 0, dir, true);  // the inode's own watches only
    w->moved(a, b);
  }
}

void Vfs::check_new_name(const std::string& p) {
  if (p == "/" || mount_ancestor(p)) throw VfsError{kEEXIST, p};
  size_t slash = p.find_last_of('/');
  if (stat(slash == 0 ? "/" : p.substr(0, slash)).type != NodeType::kDirectory) throw VfsError{kENOTDIR, p};
  Located l = locate(p);
  if (l.rel == "/" || l.mount->lstat(l.rel)) throw VfsError{kEEXIST, p};
}

void Vfs::symlink(std::string_view target, std::string_view path) {
  // As the kernel's getname(): an empty or overlong target first.
  if (target.empty()) throw VfsError{kENOENT, std::string(path)};
  if (target.size() >= kMaxPath) throw VfsError{kENAMETOOLONG, std::string(path)};
  std::string p = resolve(path, false);
  check_new_name(p);
  Located l = locate(p);
  refusing(p, true, [&] { l.mount->mknod(l.rel, NodeType::kSymlink, std::string(target)); });
  notify(p, kInCreate, false);
}

void Vfs::mknod(std::string_view path, NodeType type, std::string_view data) {
  if (type != NodeType::kSocket && type != NodeType::kFifo) throw VfsError{kEINVAL, std::string(path)};
  std::string p = resolve(path, false);
  check_new_name(p);
  Located l = locate(p);
  refusing(p, true, [&] { l.mount->mknod(l.rel, type, std::string(data)); });
  notify(p, kInCreate, false);
}

std::pair<NodeType, std::string> Vfs::node(std::string_view path) {
  std::string p = resolve(path);
  NodeType type = stat(p).type;
  if (type != NodeType::kSocket && type != NodeType::kFifo) return {type, {}};
  Located l = locate(p);
  return {type, l.mount->node_data(l.rel)};
}

void Vfs::link(std::string_view from, std::string_view to) {
  std::string a = resolve(from, false);  // bionic's link() is linkat(..., 0): a link names itself
  VStat src = stat(a, false);
  std::string b = resolve(to, false);
  check_new_name(b);
  Located la = locate(a), lb = locate(b);
  if (!lb.mount->writable()) throw VfsError{kEROFS, b};
  if (la.mount != lb.mount) throw VfsError{kEXDEV, a};
  if (src.type == NodeType::kDirectory) throw VfsError{kEPERM, a};
  throw VfsError{kEACCES, b};  // SELinux: no `link` on app_data_file (create_file_perms)
}

void Vfs::set_mtime(std::string_view path, int64_t seconds, bool follow) {
  std::string p = resolve(path, follow);
  Located l = locate(p);
  refusing(p, false, [&] { l.mount->set_mtime(l.rel, seconds); });
  notify(p, kInAttrib, is_directory(p));
}

std::vector<uint8_t> Vfs::getxattr(std::string_view path, const std::string& name) {
  std::string p = resolve(path);
  Located l = locate(p);
  return l.mount->getxattr(l.rel, name);
}

void Vfs::setxattr(std::string_view path, const std::string& name, std::span<const uint8_t> value, int flags) {
  std::string p = resolve(path);
  Located l = locate(p);
  refusing(p, false, [&] { l.mount->setxattr(l.rel, name, value, flags); });
  notify(p, kInAttrib, is_directory(p));
}

std::vector<std::string> Vfs::listxattr(std::string_view path) {
  std::string p = resolve(path);
  Located l = locate(p);
  return l.mount->listxattr(l.rel);
}

void Vfs::removexattr(std::string_view path, const std::string& name) {
  std::string p = resolve(path);
  Located l = locate(p);
  refusing(p, false, [&] { l.mount->removexattr(l.rel, name); });
  notify(p, kInAttrib, is_directory(p));
}

void Vfs::chmod(std::string_view path, uint32_t mode) {
  std::string p = resolve(path);
  Located l = locate(p);
  refusing(p, false, [&] { l.mount->chmod(l.rel, mode); });
  notify(p, kInAttrib, is_directory(p));
}

void Vfs::fchmod(int32_t fd, uint32_t mode) {
  Fd& e = fd_entry(fd);
  if (e.path.empty() || e.file->stat().type != NodeType::kFile) return;  // sockets, pipes: no mode to change
  chmod(e.path, mode);
}

bool Vfs::writable(std::string_view path) {
  const Located l = locate(resolve(path));
  return l.mount->writable_at(l.rel);
}

void Vfs::require_writable(std::string_view path) {
  std::string p = resolve(path);
  refusing(p, false, [&] {
    const Located l = locate(p);
    if (!l.mount->writable_at(l.rel)) throw VfsError{kEROFS, p};
  });
}

void Vfs::require_readable(std::string_view path) {
  const std::string p = resolve(path);
  const Located l = locate(p);
  l.mount->require_readable(l.rel);
}

int32_t Vfs::open(std::string_view path, int32_t flags, uint32_t mode) {
  if (fds_.size() >= kMaxOpenFiles) throw VfsError{kEMFILE, std::string(path)};
  // O_CREAT | O_EXCL fails on any existing name, a symbolic link included.
  bool excl = (flags & kO_CREAT) && (flags & kO_EXCL);
  std::string p = resolve(path, !(flags & kO_NOFOLLOW) && !excl);
  Located l = locate(p);
  if ((flags & kO_NOFOLLOW) && !excl) {
    auto st = l.mount->lstat(l.rel);
    if (st && st->type == NodeType::kSymlink) throw VfsError{kELOOP, p};
  }
  // fsnotify_create for a new name, IN_MODIFY for the truncation of O_TRUNC.
  bool watching = !inotify_.empty() && !watchers().empty();
  bool existed = watching && (flags & kO_CREAT) && l.mount->lstat(l.rel).has_value();
  auto entry = std::make_shared<Fd>();
  const std::optional<int32_t> again = descriptor_link(p);
  if (again) {
    // proc_fd_link's file, opened anew: its own offset and flags. A socket cannot be (sock_no_open).
    const Fd& open = fd_entry(*again);
    const VStat st = open.file->stat();
    if (st.type == NodeType::kSocket) throw VfsError{kENXIO, p};
    if (excl) throw VfsError{kEEXIST, p};
    if ((flags & kO_DIRECTORY) && st.type != NodeType::kDirectory) throw VfsError{kENOTDIR, p};
    entry->file = open.file;
    if ((flags & kO_TRUNC) && (flags & kO_ACCMODE) != kO_RDONLY && st.type == NodeType::kFile) entry->file->truncate(0);
  }
  try {
    if (!again) refusing(p, (flags & kO_CREAT) != 0, [&] { entry->file = std::shared_ptr<OpenFile>(l.mount->open(l.rel, flags, mode)); });
  } catch (const VfsError& e) {
    // A directory that exists as the parent of a mount point only (stat), as any other directory.
    if (e.err != kENOENT || (flags & kO_CREAT) || !mount_ancestor(p)) throw;
    if ((flags & kO_ACCMODE) != kO_RDONLY) throw VfsError{kEISDIR, p};
    entry->file = std::make_shared<ImageFile>(std::make_shared<const std::vector<uint8_t>>(), stat(p, false));
  }
  // What F_GETFL reports: the flags of the opening itself are not kept (do_dentry_open).
  constexpr int32_t kNoctty = 0400;
  entry->flags = flags & ~(kO_CREAT | kO_EXCL | kO_TRUNC | kO_CLOEXEC | kNoctty);
  entry->path = again ? fd_path(*again) : p;
  int32_t fd = lowest_free_fd();
  fds_[fd] = std::move(entry);
  if (flags & kO_CLOEXEC) close_on_exec_.insert(fd);
  if (watching && !again) {
    if ((flags & kO_CREAT) && !existed) {
      notify(p, kInCreate, false);
    } else if ((flags & kO_TRUNC) && (flags & kO_ACCMODE) != kO_RDONLY && !is_directory(p)) {
      notify(p, kInModify, false);
    }
  }
  return fd;
}

int32_t Vfs::install(std::shared_ptr<OpenFile> file, int32_t flags, std::string path) {
  if (fds_.size() >= kMaxOpenFiles) throw VfsError{kEMFILE, path};
  auto entry = std::make_shared<Fd>();
  entry->file = std::move(file);
  entry->flags = flags & ~kO_CLOEXEC;
  entry->path = std::move(path);
  int32_t fd = lowest_free_fd();
  fds_[fd] = std::move(entry);
  if (flags & kO_CLOEXEC) close_on_exec_.insert(fd);
  return fd;
}

std::vector<int32_t> Vfs::open_descriptors(int32_t first, int32_t last) const {
  std::vector<int32_t> found;
  for (auto it = fds_.lower_bound(first); it != fds_.end() && it->first <= last; ++it) found.push_back(it->first);
  return found;
}
bool Vfs::close_on_exec(int32_t fd) {
  fd_entry(fd);
  return close_on_exec_.count(fd) != 0;
}
void Vfs::set_close_on_exec(int32_t fd, bool on) {
  fd_entry(fd);
  if (on) close_on_exec_.insert(fd);
  else close_on_exec_.erase(fd);
}

int32_t Vfs::lowest_free_fd() const {
  int32_t fd = 3;
  while (fds_.count(fd)) ++fd;
  return fd;
}

int32_t Vfs::dup(int32_t fd) {
  std::shared_ptr<Fd> description = fds_.count(fd) ? fds_.at(fd) : nullptr;
  if (!description) throw VfsError{kEBADF, "fd " + std::to_string(fd)};
  if (fds_.size() >= kMaxOpenFiles) throw VfsError{kEMFILE, description->path};
  int32_t copy = lowest_free_fd();
  fds_[copy] = std::move(description);
  return copy;
}

int32_t Vfs::dup_from(int32_t fd, int32_t first, bool close_on_exec) {
  fd_entry(fd);
  if (fds_.size() >= kMaxOpenFiles) throw VfsError{kEMFILE, "fcntl"};
  int32_t copy = std::max(first, 3);
  while (fds_.count(copy)) ++copy;
  if (copy >= int32_t(kMaxOpenFiles)) throw VfsError{kEMFILE, "fcntl"};
  fds_[copy] = fds_.at(fd);
  if (close_on_exec) close_on_exec_.insert(copy);
  return copy;
}

void Vfs::dup2(int32_t fd, int32_t newfd) {
  auto it = fds_.find(fd);
  if (it == fds_.end() || newfd < 3) throw VfsError{kEBADF, "fd " + std::to_string(fd)};
  if (newfd == fd) return;
  if (!fds_.count(newfd) && fds_.size() >= kMaxOpenFiles) throw VfsError{kEMFILE, it->second->path};
  fds_[newfd] = it->second;  // the previous file of newfd is closed with its last descriptor
  close_on_exec_.erase(newfd);
}

Vfs::Fd& Vfs::fd_entry(int32_t fd) {
  auto it = fds_.find(fd);
  if (it == fds_.end()) throw VfsError{kEBADF, "fd " + std::to_string(fd)};
  return *it->second;
}

void Vfs::close(int32_t fd) {
  if (!fds_.erase(fd)) throw VfsError{kEBADF, "fd " + std::to_string(fd)};
  close_on_exec_.erase(fd);
}

size_t Vfs::read(int32_t fd, std::span<uint8_t> out) {
  Fd& e = fd_entry(fd);
  if ((e.flags & kO_ACCMODE) == kO_WRONLY) throw VfsError{kEBADF, e.path};
  size_t n = e.file->read(e.pos, out);
  e.pos += n;
  return n;
}

size_t Vfs::write(int32_t fd, std::span<const uint8_t> data) {
  Fd& e = fd_entry(fd);
  if ((e.flags & kO_ACCMODE) == kO_RDONLY) throw VfsError{kEBADF, e.path};
  if (e.flags & kO_APPEND) e.pos = e.file->stat().size;
  size_t n = e.file->write(e.pos, data);
  e.pos += n;
  if (n > 0 && !inotify_.empty() && !e.path.empty()) notify(e.path, kInModify, false);  // fsnotify_modify
  return n;
}

size_t Vfs::pread(int32_t fd, std::span<uint8_t> out, uint64_t offset) {
  Fd& e = fd_entry(fd);
  if (!e.file->seekable()) throw VfsError{kESPIPE, e.path};
  if ((e.flags & kO_ACCMODE) == kO_WRONLY) throw VfsError{kEBADF, e.path};
  return e.file->read(offset, out);
}

size_t Vfs::pwrite(int32_t fd, std::span<const uint8_t> data, uint64_t offset) {
  Fd& e = fd_entry(fd);
  if (!e.file->seekable()) throw VfsError{kESPIPE, e.path};
  if ((e.flags & kO_ACCMODE) == kO_RDONLY) throw VfsError{kEBADF, e.path};
  size_t n = e.file->write(offset, data);
  if (n > 0 && !inotify_.empty() && !e.path.empty()) notify(e.path, kInModify, false);
  return n;
}

int64_t Vfs::lseek(int32_t fd, int64_t offset, int32_t whence) {
  Fd& e = fd_entry(fd);
  if (!e.file->seekable()) {
    NodeType type = e.file->stat().type;
    if (type == NodeType::kSocket || type == NodeType::kFifo) throw VfsError{kESPIPE, e.path};
    return 0;
  }
  int64_t base = whence == 0 ? 0 : whence == 1 ? int64_t(e.pos) : whence == 2 ? int64_t(e.file->stat().size) : -1;
  if (base < 0) throw VfsError{kEINVAL, e.path};
  int64_t pos = base + offset;
  if (pos < 0) throw VfsError{kEINVAL, e.path};
  e.pos = uint64_t(pos);
  return pos;
}

VStat Vfs::fstat(int32_t fd) { return fd_entry(fd).file->stat(); }

void Vfs::ftruncate(int32_t fd, uint64_t size) {
  Fd& e = fd_entry(fd);
  if ((e.flags & kO_ACCMODE) == kO_RDONLY) throw VfsError{kEINVAL, e.path};
  e.file->truncate(size);
  if (!inotify_.empty() && !e.path.empty()) notify(e.path, kInModify, false);
}

void Vfs::fsync(int32_t fd) { fd_entry(fd).file->sync(); }
int32_t Vfs::open_flags(int32_t fd) { return fd_entry(fd).flags; }
void Vfs::set_status_flags(int32_t fd, int32_t flags) {
  Fd& e = fd_entry(fd);
  constexpr int32_t kChangeable = kO_APPEND | kO_NONBLOCK;
  e.flags = (e.flags & ~kChangeable) | (flags & kChangeable);
}
std::string Vfs::fd_path(int32_t fd) { return fd_entry(fd).path; }

std::shared_ptr<void> Vfs::description(int32_t fd) {
  auto it = fds_.find(fd);
  if (it == fds_.end()) throw VfsError{kEBADF, "fd " + std::to_string(fd)};
  return it->second;
}

int32_t Vfs::install_description(std::shared_ptr<void> description) {
  if (fds_.size() >= kMaxOpenFiles) throw VfsError{kEMFILE, "SCM_RIGHTS"};
  int32_t fd = lowest_free_fd();
  fds_[fd] = std::static_pointer_cast<Fd>(description);
  return fd;
}

std::shared_ptr<OpenFile> Vfs::open_file(int32_t fd) { return fd_entry(fd).file; }

// --- inotify -------------------------------------------------------------------------------------

int32_t Vfs::inotify_init(int32_t flags, std::shared_ptr<InotifyFile> file) {
  if (flags & ~(kO_NONBLOCK | 02000000)) throw VfsError{kEINVAL, "inotify_init1"};  // IN_NONBLOCK, IN_CLOEXEC
  if (!file) file = std::make_shared<InotifyFile>();
  int32_t fd = install(file, kO_RDONLY | (flags & (kO_NONBLOCK | kO_CLOEXEC)), {});
  inotify_.push_back(file);
  return fd;
}

std::shared_ptr<InotifyFile> Vfs::inotify(int32_t fd) {
  auto file = std::dynamic_pointer_cast<InotifyFile>(fd_entry(fd).file);
  if (!file) throw VfsError{kEINVAL, "inotify"};
  return file;
}

// inotify_add_watch: the path must exist (ENOENT), be a directory with
// IN_ONLYDIR (ENOTDIR); IN_DONT_FOLLOW watches a symbolic link itself.
int32_t Vfs::inotify_add_watch(int32_t fd, std::string_view path, uint32_t mask) {
  auto file = inotify(fd);
  std::string p = resolve(path, !(mask & kInDontFollow));
  VStat st = stat(p, false);
  if ((mask & kInOnlyDir) && st.type != NodeType::kDirectory) throw VfsError{kENOTDIR, p};
  return file->add_watch(p, mask);
}

void Vfs::inotify_rm_watch(int32_t fd, int32_t wd) { inotify(fd)->rm_watch(wd); }

std::vector<std::shared_ptr<InotifyFile>> Vfs::watchers() {
  std::vector<std::shared_ptr<InotifyFile>> live;
  for (auto it = inotify_.begin(); it != inotify_.end();) {
    if (auto file = it->lock()) {
      live.push_back(std::move(file));
      ++it;
    } else {
      it = inotify_.erase(it);
    }
  }
  return live;
}

void Vfs::notify(const std::string& subject, uint32_t event, bool dir, uint32_t cookie) {
  if (inotify_.empty() || subject.empty() || subject[0] != '/') return;  // sockets and pipes have no path
  for (auto& w : watchers()) w->event(subject, event, cookie, dir);
}

bool Vfs::is_directory(const std::string& resolved) {
  try {
    return stat(resolved, false).type == NodeType::kDirectory;
  } catch (const VfsError&) {
    return false;
  }
}

std::vector<uint8_t> Vfs::read_file(std::string_view path, uint64_t max_size) {
  int32_t fd = open(path, kO_RDONLY, 0);
  std::vector<uint8_t> out;
  try {
    VStat st = fstat(fd);
    if (st.type == NodeType::kDirectory) throw VfsError{kEISDIR, std::string(path)};
    if (st.size > max_size) throw VfsError{kEFBIG, std::string(path)};
    out.resize(size_t(st.size));
    size_t got = 0;
    while (got < out.size()) {
      size_t n = read(fd, std::span(out).subspan(got));
      if (n == 0) break;
      got += n;
    }
    // The files of /proc give no size: read to their end.
    while (st.size == 0 && st.type == NodeType::kFile) {
      out.resize(got + 4096);
      size_t n = read(fd, std::span(out).subspan(got));
      if (n == 0) break;
      got += n;
      if (got > max_size) throw VfsError{kEFBIG, std::string(path)};
    }
    out.resize(got);
  } catch (...) {
    close(fd);
    throw;
  }
  close(fd);
  return out;
}

void Vfs::write_file(std::string_view path, std::span<const uint8_t> data) {
  int32_t fd = open(path, kO_WRONLY | kO_CREAT | kO_TRUNC, 0600);
  try {
    size_t done = 0;
    while (done < data.size()) done += write(fd, data.subspan(done));
  } catch (...) {
    close(fd);
    throw;
  }
  close(fd);
}

// --- Standard Android layout ---------------------------------------------------------------------

std::shared_ptr<Vfs> make_android_vfs(const LayoutOptions& o) {
  auto vfs = make_device_vfs(o);
  mount_application(*vfs, o);
  return vfs;
}

std::vector<uint32_t> supplementary_groups() {
  constexpr uint32_t kInet = 3003, kEverybody = 9997, kPerUser = 100000, kFirstApp = 10000, kLastApp = 19999;
  const uint32_t uid = owner_uid(), app = uid % kPerUser;
  if (app < kFirstApp || app > kLastApp) return {kInet, kEverybody};
  return {kInet, kEverybody, uid - kFirstApp + 20000, app - kFirstApp + 50000};
}

// A package name comes from an application's manifest and becomes a path component of the mounts
// below: only Java package names are accepted.
static bool is_package_name(const std::string& package) {
  bool valid = !package.empty() && package.size() <= kMaxName;
  bool segment_start = true;
  for (char c : package) {
    bool letter = (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || c == '_';
    bool digit = c >= '0' && c <= '9';
    if (c == '.') {
      valid &= !segment_start;
      segment_start = true;
    } else {
      valid &= letter || (digit && !segment_start);
      segment_start = false;
    }
  }
  return valid && !segment_start;
}

bool Vfs::mount_shared_user_data(const std::string& package) {
  if (packages_root_.empty() || !is_package_name(package)) return false;
  // <data root>/<this package>/packages, beside which every package has its own area (mount_application).
  const std::filesystem::path area = packages_root_.parent_path(), other = area.parent_path() / encode_host_name(package);
  if (other == area) return true;
  bool chimera = false;
  {
    std::shared_lock<std::shared_mutex> guard(mounts_lock_);
    if (mounts_.count("/data/user/0/" + package)) return true;
    chimera = mounts_.count("/data/user_de/0/" + package + "/app_chimera") != 0;
  }
  // Google Play services' code, which other packages only read (mount_application): the shared user owns it.
  if (chimera) mount("/data/user_de/0/" + package + "/app_chimera", host_mount(other / "data_de" / "app_chimera", false));
  mount("/data/data/" + package, host_mount(other / "data", false));
  mount("/data/user/0/" + package, host_mount(other / "data", false));
  mount("/data/user_de/0/" + package, host_mount(other / "data_de", false));
  return true;
}

bool Vfs::remove_package_data(const std::string& package) {
  // Beside the applications' areas, the data root has the device's own folders ("app", "sdcard"...), none with a dot.
  if (packages_root_.empty() || !is_package_name(package) || package.find('.') == std::string::npos) return false;
  const std::filesystem::path area = packages_root_.parent_path(), data_root = area.parent_path();
  const std::string name = encode_host_name(package);
  const std::filesystem::path own = data_root / path_from_utf8(name);
  if (own == area) return false;
  {
    std::unique_lock<std::shared_mutex> guard(mounts_lock_);
    for (const char* parent : {"/data/data/", "/data/user/0/", "/data/user_de/0/"}) {
      auto it = mounts_.find(parent + package);
      if (it == mounts_.end()) continue;
      replaced_.push_back(std::move(it->second));
      mounts_.erase(it);
    }
  }
  bool gone = remove_host_tree(own);
  std::error_code ec;
  for (const auto& other : std::filesystem::directory_iterator(data_root, ec)) {
    gone &= remove_host_tree(other.path() / "packages" / path_from_utf8(name));
  }
  for (const char* kind : {"data", "media", "obb"}) {
    gone &= remove_host_tree(data_root / "sdcard" / "Android" / kind / path_from_utf8(name));
  }
  return gone;
}

void mount_application(Vfs& vfs, const LayoutOptions& o) {
  if (!is_package_name(o.package)) throw std::invalid_argument("nom de paquet invalide : " + o.package.substr(0, 64));
  std::filesystem::path app = o.data_root / encode_host_name(o.package);
  // /data/app: the applications installed at run time (PackageInstallerService), shared by every
  // process of the device; the launched application's own files are a mount of their own below.
  {
    std::error_code ec;
    std::filesystem::create_directories(o.data_root / "app", ec);
  }
  process_view().aarch64 = o.native_abi_dir == "arm64";
  vfs.mount("/data/app", host_mount(o.data_root / "app", false));
  if (!o.app_files.empty()) vfs.mount("/data/app/" + o.package, memory_mount(o.app_files));
  if (!o.native_libs.empty()) vfs.mount("/data/app/" + o.package + "/lib/" + o.native_abi_dir, memory_mount(o.native_libs));
  if (!o.launched_apk.empty() && o.launched_package != o.package) {
    if (!is_package_name(o.launched_package)) {
      throw std::invalid_argument("nom de paquet invalide : " + o.launched_package.substr(0, 64));
    }
    vfs.mount("/data/app/" + o.launched_package, host_files_mount({{"base.apk", o.launched_apk}}));
  }
  vfs.mount("/data/data/" + o.package, host_mount(app / "data", false));
  vfs.mount("/data/user/0/" + o.package, host_mount(app / "data", false));
  vfs.mount("/data/user_de/0/" + o.package, host_mount(app / "data_de", false));
  // The code Google Play services shares with every application (Chimera's modules: Dynamite's
  // loader, Cronet, maps), which their class loaders open in the service's device-protected
  // directory: the only files there that others may read. Nothing else of it is visible here.
  const std::string gms = "com.google.android.gms";
  if (o.package != gms && (vfs.exists("/product/priv-app/PrebuiltGmsCore") ||
                           vfs.exists("/system/product/priv-app/PrebuiltGmsCore"))) {
    vfs.mount("/data/user_de/0/" + gms + "/app_chimera",
              host_mount(o.data_root / encode_host_name(gms) / "data_de" / "app_chimera", true));
  }
  vfs.packages_root_ = app / "packages";
  vfs.mount("/data/local/tmp", host_mount(app / "tmp", false));
  // State of the local system services (settings), per application like the rest.
  vfs.mount("/data/system", host_mount(app / "system", false));
  // system_server's per-user state, device- and credential-encrypted (accounts_de.db and
  // accounts_ce.db of AccountManagerService, the ringtone caches of SettingsProvider).
  vfs.mount("/data/system_de", host_mount(app / "system_de", false));
  vfs.mount("/data/system_ce", host_mount(app / "system_ce", false));
  // vold's per-user directories of the system's modules (/data/misc_de/0, /data/misc_ce/0):
  // GmsCore keeps its checkin backup in /data/misc_ce/0/checkin.
  vfs.mount("/data/misc_de", host_mount(app / "misc_de", false));
  // /data/misc: the system's own state (keystore2's keys, /data/misc/keystore).
  vfs.mount("/data/misc", host_mount(app / "misc", false));
  {
    std::error_code ec;  // vold_prepare_subdirs; not created: the backup fails, as without it
    std::filesystem::create_directories(app / "misc_ce" / "0" / "checkin", ec);
  }
  vfs.mount("/data/misc_ce", host_mount(app / "misc_ce", false));
  // The shared storage: one for the device, whose applications share their photos and documents.
  // Also under the names the media provider uses: the file system below FUSE (/data/media), and
  // the FUSE one (/mnt/user/0, FileUtils.toFuseFile).
  const std::filesystem::path shared = o.data_root / "sdcard";
  {
    std::error_code ec;
    std::filesystem::create_directories(shared, ec);
    // One folder per package, before: what an application had there is moved.
    if (std::filesystem::is_directory(app / "sdcard", ec)) merge_host_directory(app / "sdcard", shared);
  }
  std::optional<AppStoragePolicy> policy;
  if (!o.all_app_storage) policy.emplace(o.package);
  for (const char* name : {"/storage/emulated/0", "/sdcard", "/data/media/0", "/mnt/user/0/emulated/0"}) {
    vfs.mount(name, std::make_unique<HostMount>(shared, false, policy));
  }
}

std::shared_ptr<Vfs> make_device_vfs(const LayoutOptions& o) {
  auto vfs = std::make_shared<Vfs>();
  if (o.system) {
    std::shared_ptr<image::FileSystem> fs(o.system, const_cast<image::FileSystem*>(&o.system->fs()));
    // A system-as-root image provides "/" (with /system inside); otherwise
    // the partition is the /system tree.
    bool as_root = o.system->fs_path("/system") == "/system";
    if (as_root) {
      vfs->mount("/", image_mount(fs, "/"));
    } else {
      vfs->mount("/", host_mount(o.data_root / "root", false));
      vfs->mount("/system", image_mount(fs, "/"));
    }
    vfs->mount("/apex", apex_mount(o.system, o.apex_cache));
    // aconfig flag storage, laid out by aconfigd at boot from each partition's
    // etc/aconfig: /metadata/aconfig/maps/<container>.package.map and
    // .flag.map, /metadata/aconfig/boot/<container>.val and .info (the
    // image's default values; no overrides are applied).
    std::string sys = as_root ? "/system" : "";
    std::map<std::string, std::string> maps, boot;
    for (const auto& [container, dir] : {std::pair<std::string, std::string>{"system", sys + "/etc/aconfig"},
                                         {"system_ext", sys + "/system_ext/etc/aconfig"},
                                         {"product", sys + "/product/etc/aconfig"}}) {
      maps[container + ".package.map"] = dir + "/package.map";
      maps[container + ".flag.map"] = dir + "/flag.map";
      boot[container + ".val"] = dir + "/flag.val";
      boot[container + ".info"] = dir + "/flag.info";
    }
    vfs->mount("/metadata/aconfig/maps", alias_mount(fs, maps));
    vfs->mount("/metadata/aconfig/boot", alias_mount(fs, boot));
  } else if (!o.base_dir.empty()) {
    vfs->mount("/", host_mount(o.base_dir, true));
  } else {
    vfs->mount("/", host_mount(o.data_root / "root", true));
  }
  vfs->mount("/dev", dev_mount());
  vfs->mount("/proc", proc_mount(*vfs));
  vfs->mount("/sys", sys_mount());
  return vfs;
}

}  // namespace aa::vfs
