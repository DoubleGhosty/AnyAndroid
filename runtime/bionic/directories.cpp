// dirent.h: directories read through a descriptor the VFS opened, as bionic does (libc/bionic/
// dirent.cpp, scandir.cpp). The kernel's getdents64 is a list of the names taken at the first read,
// and again after rewinddir: "." and ".." first, then the VFS's order; d_off counts the entries.

#include <algorithm>
#include <cstring>
#include <memory>
#include <mutex>
#include <string>
#include <vector>

#include "bionic/files.h"
#include "bionic/internal.h"

namespace aa::bionic {

// DIR: its descriptor first, where applications that copied the structure read it (dirent.cpp).
struct Dir {
  int fd = -1;
  std::mutex lock;
  bool listed = false;
  std::string path;
  std::vector<std::string> names;
  size_t next = 0;
  LinuxDirent entry{};
};

namespace {

void check(const Dir* d, const char* function) {
  if (!d) fortify_fatal(std::string(function) + ": null DIR*");
}

uint8_t dirent_type(vfs::NodeType t) {
  switch (t) {
    case vfs::NodeType::kFifo: return 1;
    case vfs::NodeType::kCharDevice: return 2;
    case vfs::NodeType::kDirectory: return 4;
    case vfs::NodeType::kFile: return 8;
    case vfs::NodeType::kSymlink: return 10;
    case vfs::NodeType::kSocket: return 12;
  }
  return 0;
}

Dir* new_dir(int fd) {
  auto* d = new Dir;
  d->fd = fd;
  return d;
}

bool list(Dir* d) {
  if (d->listed) return true;
  if (done([&](vfs::Vfs& v) {
        d->path = v.fd_path(d->fd);
        d->names = {".", ".."};
        for (std::string& name : v.list(d->path)) d->names.push_back(std::move(name));
      })) {
    d->names.clear();
    if (error_number() != kENOENT) return false;
    set_errno(0);  // a directory removed since it was opened: empty
  }
  return d->listed = true;
}

LinuxDirent* read_locked(Dir* d) {
  const int saved = error_number();
  if (!list(d)) return nullptr;
  set_errno(saved);  // the end leaves errno as it was
  if (d->next >= d->names.size()) return nullptr;
  const std::string& name = d->names[d->next++];
  LinuxDirent& e = d->entry;
  e = {};
  e.d_off = int64_t(d->next);
  e.d_reclen = sizeof e;
  std::memcpy(e.d_name, name.data(), std::min<size_t>(name.size(), sizeof e.d_name - 1));
  const std::string path = name == "." ? d->path : vfs::Vfs::normalize(name, d->path);
  done([&](vfs::Vfs& v) {
    const vfs::VStat s = v.stat(path, false);
    e.d_ino = s.ino;
    e.d_type = dirent_type(s.type);
  });
  set_errno(saved);  // an entry gone since keeps DT_UNKNOWN
  return &e;
}

Dir* AA_SYSV bi_opendir(const char* path) { return open_directory(path); }
Dir* AA_SYSV bi_fdopendir(int fd) {
  LinuxStat s;
  if (stat_at(fd, "", &s, kAtEmptyPath)) return nullptr;
  if ((s.st_mode & 0170000) != 0040000) return set_errno(kENOTDIR), nullptr;
  return new_dir(fd);
}
LinuxDirent* AA_SYSV bi_readdir(Dir* d) {
  check(d, "readdir");
  return read_directory(d);
}
int AA_SYSV bi_readdir_r(Dir* d, LinuxDirent* entry, LinuxDirent** result) {
  check(d, "readdir_r");
  const int saved = error_number();
  *result = nullptr;
  set_errno(0);
  std::lock_guard<std::mutex> lock(d->lock);
  const LinuxDirent* next = read_locked(d);
  const int error = next ? 0 : error_number();
  if (next) {
    *entry = *next;
    *result = entry;
  }
  set_errno(saved);
  return error;
}
int AA_SYSV bi_closedir(Dir* d) { return close_directory(d); }
void AA_SYSV bi_rewinddir(Dir* d) {
  check(d, "rewinddir");
  std::lock_guard<std::mutex> lock(d->lock);
  d->next = 0;
  d->listed = false;
}
void AA_SYSV bi_seekdir(Dir* d, int64_t offset) {
  check(d, "seekdir");
  std::lock_guard<std::mutex> lock(d->lock);
  if (offset >= 0) d->next = size_t(offset);
}
int64_t AA_SYSV bi_telldir(Dir* d) {
  check(d, "telldir");
  std::lock_guard<std::mutex> lock(d->lock);
  return int64_t(d->next);
}
int AA_SYSV bi_dirfd(Dir* d) {
  check(d, "dirfd");
  return d->fd;
}

int AA_SYSV bi_alphasort(const LinuxDirent** a, const LinuxDirent** b) {  // strcoll, in the C locale
  return std::strcmp((*a)->d_name, (*b)->d_name);
}

// scandir: the entries `filter` keeps, each malloc'ed, sorted by `compare`.
using Filter = int(AA_SYSV*)(const LinuxDirent*);
using CompareEntries = int(AA_SYSV*)(const LinuxDirent**, const LinuxDirent**);
int AA_SYSV bi_scandirat(int parent, const char* path, LinuxDirent*** out, Filter filter, CompareEntries compare) {
  const int fd = open_at(parent, path, vfs::kO_RDONLY | vfs::kO_DIRECTORY | vfs::kO_CLOEXEC, 0);
  if (fd < 0) return -1;
  Dir* d = new_dir(fd);
  std::vector<LinuxDirent*> kept;
  while (const LinuxDirent* e = read_directory(d)) {
    if (filter && !filter(e)) continue;
    auto* copy = static_cast<LinuxDirent*>(allocate(sizeof(LinuxDirent)));
    if (!copy) break;
    *copy = *e;
    kept.push_back(copy);
  }
  close_directory(d);
  LinuxDirent** names = nullptr;
  if (!kept.empty()) {
    names = static_cast<LinuxDirent**>(allocate(kept.size() * sizeof(LinuxDirent*)));
    if (!names) {
      for (LinuxDirent* e : kept) std::free(e);
      return -1;
    }
    std::copy(kept.begin(), kept.end(), names);
    if (compare) {
      sort_items(names, kept.size(), sizeof(LinuxDirent*), reinterpret_cast<int(AA_SYSV*)(const void*, const void*)>(compare));
    }
  }
  *out = names;
  return int(kept.size());
}
int AA_SYSV bi_scandir(const char* path, LinuxDirent*** out, Filter filter, CompareEntries compare) {
  return bi_scandirat(kAtFdCwd, path, out, filter, compare);
}

}  // namespace

Dir* open_directory(const char* path) {
  const int fd = open_at(kAtFdCwd, path, vfs::kO_RDONLY | vfs::kO_DIRECTORY | vfs::kO_CLOEXEC, 0);
  return fd < 0 ? nullptr : new_dir(fd);
}
LinuxDirent* read_directory(Dir* d) {
  std::lock_guard<std::mutex> lock(d->lock);
  return read_locked(d);
}
int close_directory(Dir* d) {
  if (!d) return fail(kEINVAL);
  const int fd = d->fd;
  delete d;
  return fd_close(fd);
}
int directory_descriptor(const Dir* d) { return d->fd; }

void add_directories(Table& t) {
  t["opendir"] = addr(&bi_opendir);
  t["fdopendir"] = addr(&bi_fdopendir);
  t["readdir"] = t["readdir64"] = addr(&bi_readdir);
  t["readdir_r"] = t["readdir64_r"] = addr(&bi_readdir_r);
  t["closedir"] = addr(&bi_closedir);
  t["rewinddir"] = addr(&bi_rewinddir);
  t["seekdir"] = addr(&bi_seekdir);
  t["telldir"] = addr(&bi_telldir);
  t["dirfd"] = addr(&bi_dirfd);
  t["alphasort"] = t["alphasort64"] = addr(&bi_alphasort);
  t["scandir"] = t["scandir64"] = addr(&bi_scandir);
  t["scandirat"] = t["scandirat64"] = addr(&bi_scandirat);
}

}  // namespace aa::bionic
