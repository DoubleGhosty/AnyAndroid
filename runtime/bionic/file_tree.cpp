// fts.h and ftw.h: walks of a file hierarchy, the algorithm of bionic's fts.c (OpenBSD's) and ftw.cpp.
// The structures are the ones applications read; those of an arm64 library point to its own struct
// stat. One shortcut is left out: FTS_NOSTAT does not count a directory's links to tell how many
// subdirectories it has (the VFS always says 2), the entries' types tell them.

#include <algorithm>
#include <cstddef>
#include <cstdint>
#include <cstdlib>
#include <cstring>
#include <string_view>
#include <utility>

#include "bionic/files.h"
#include "bionic/internal.h"

namespace aa::bionic {

namespace {

// FTSENT and FTS (fts.h).
struct Entry {
  Entry *cycle, *parent, *link;
  int64_t number;  // the caller's
  void* pointer;   // the caller's
  char *accpath, *path;
  int error, symfd;
  size_t pathlen, namelen;
  uint64_t ino, dev;
  uint32_t nlink;
  int16_t level;
  uint16_t info, flags, instr;
  void* statp;
  char name[1];
};
static_assert(offsetof(Entry, statp) == 112 && offsetof(Entry, name) == 120);
using CompareEntries = int(AA_SYSV*)(const Entry**, const Entry**);
struct Tree {
  Entry *cur, *child, **array;
  uint64_t dev;
  char* path;
  int rfd;
  size_t pathlen;
  int nitems;
  CompareEntries compare;
  int options;

  bool has(int option) const { return options & option; }
};
static_assert(offsetof(Tree, options) == 72);

enum Info : uint16_t {
  kD = 1, kDc, kDefault, kDnr, kDot, kDp, kErr, kF, kInit, kNs, kNsok, kSl, kSlNone
};
enum Instruction : uint16_t { kAgain = 1, kFollow, kNoInstruction, kSkip };
constexpr uint16_t kDontChdir = 1, kSymFollow = 2;  // flags
constexpr int kComFollow = 1, kLogical = 2, kNoChdir = 4, kNoStat = 8, kPhysical = 0x10, kSeeDot = 0x20, kXdev = 0x40,
              kOptionMask = 0xff, kNameOnly = 0x1000, kStop = 0x2000, kForFtw = 0x4000;
constexpr int kArm64Stat = 0x8000;  // ours: whose struct stat
constexpr int kRootParentLevel = -1, kRootLevel = 0, kMaxLevel = 0x7fff;
constexpr int kReadOnly = vfs::kO_RDONLY | vfs::kO_CLOEXEC;

bool is_dot(const char* name) { return name[0] == '.' && (!name[1] || (name[1] == '.' && !name[2])); }
int open_here() { return open_at(kAtFdCwd, ".", kReadOnly, 0); }
bool failed_chdir(const Tree* t, int fd) { return !t->has(kNoChdir) && change_directory(fd); }
void close_quietly(int fd) {
  const int saved = error_number();
  fd_close(fd);
  set_errno(saved);
}

void free_list(Entry* head) {
  while (Entry* p = head) {
    head = head->link;
    std::free(p);
  }
}

Entry* new_entry(const Tree* t, const char* name, size_t namelen) {
  constexpr size_t kAlign = 8;
  size_t size = sizeof(Entry) + namelen;
  if (!t->has(kNoStat)) size += kAlign + sizeof(LinuxStat);
  auto* p = static_cast<Entry*>(std::calloc(1, size));
  if (!p) return set_errno(kENOMEM), nullptr;
  p->path = t->path;
  p->namelen = namelen;
  p->instr = kNoInstruction;
  if (!t->has(kNoStat)) {
    p->statp = reinterpret_cast<void*>((reinterpret_cast<uintptr_t>(p->name) + namelen + 2 + kAlign - 1) & ~uintptr_t(kAlign - 1));
  }
  std::memcpy(p->name, name, namelen);
  return p;
}

// Room for `more` characters, and 256, at the end of the path.
bool grow_path(Tree* t, size_t more) {
  more += 256;
  char* p = t->pathlen + more < t->pathlen ? nullptr : static_cast<char*>(std::realloc(t->path, t->pathlen + more));
  if (!p) {
    set_errno(t->pathlen + more < t->pathlen ? kENAMETOOLONG : kENOMEM);
    std::free(t->path);
    t->path = nullptr;
    return false;
  }
  std::memset(p + t->pathlen, 0, more);
  t->pathlen += more;
  t->path = p;
  return true;
}
// The pointers into a path that has moved: from a list of entries up to the roots.
void adjust_paths(Tree* t, Entry* head) {
  auto adjust = [t](Entry* p) {
    if (p->accpath != p->name) p->accpath = t->path + (p->accpath - p->path);
    p->path = t->path;
  };
  for (Entry* p = t->child; p; p = p->link) adjust(p);
  for (Entry* p = head; p->level >= kRootLevel; p = p->link ? p->link : p->parent) adjust(p);
}

// What a node is (FTS_*), with its struct stat: of its access path, or of its name in `directory`.
uint16_t look(Tree* t, Entry* p, bool follow, int directory) {
  const char* path = directory == -1 ? p->accpath : p->name;
  const int dirfd = directory == -1 ? kAtFdCwd : directory;
  const StatLayout layout = t->has(kArm64Stat) ? StatLayout::kArm64 : StatLayout::kX86;
  LinuxStat s{};
  bool found = true, dangling = false;
  if (t->has(kLogical) || follow) {
    if (stat_at(dirfd, path, &s, 0)) {
      const int saved = error_number();
      if (!stat_at(dirfd, path, &s, kAtSymlinkNoFollow)) {
        set_errno(0);
        dangling = true;
      } else {
        p->error = saved;
        found = false;
      }
    }
  } else if (stat_at(dirfd, path, &s, kAtSymlinkNoFollow)) {
    p->error = error_number();
    found = false;
  }
  if (!found) s = {};
  if (p->statp) copy_stat(p->statp, s, layout);
  if (!found) return kNs;
  if (dangling) return kSlNone;
  switch (s.st_mode & 0170000) {
    case 0040000: break;
    case 0120000: return kSl;
    case 0100000: return kF;
    default: return kDefault;
  }
  p->dev = s.st_dev;
  p->ino = s.st_ino;
  p->nlink = uint32_t(s.st_nlink);
  if (is_dot(p->name)) return kDot;
  for (Entry* up = p->parent; up->level >= kRootLevel; up = up->parent) {  // a cycle, by links
    if (p->ino == up->ino && p->dev == up->dev) {
      p->cycle = up;
      return kDc;
    }
  }
  return kD;
}

Entry* sorted(Tree* t, Entry* head, int count) {
  if (count > t->nitems) {
    auto** a = static_cast<Entry**>(std::realloc(t->array, size_t(count + 40) * sizeof(Entry*)));
    if (!a) {  // the directory's own order
      std::free(t->array);
      t->array = nullptr;
      t->nitems = 0;
      return head;
    }
    t->nitems = count + 40;
    t->array = a;
  }
  Entry** at = t->array;
  for (Entry* p = head; p; p = p->link) *at++ = p;
  sort_items(t->array, size_t(count), sizeof(Entry*), reinterpret_cast<int(AA_SYSV*)(const void*, const void*)>(t->compare));
  for (int i = 0; i + 1 < count; ++i) t->array[i]->link = t->array[i + 1];
  t->array[count - 1]->link = nullptr;
  return t->array[0];
}

// chdir to the directory `p`, by `fd` or `path`, once sure it is still that one.
int safe_chdir(const Tree* t, const Entry* p, int fd, const char* path) {
  if (t->has(kNoChdir)) return 0;
  const int opened = fd == -1 ? open_at(kAtFdCwd, path, kReadOnly | vfs::kO_DIRECTORY, 0) : fd;
  if (opened == -1) return -1;
  LinuxStat s;
  int result = stat_at(opened, "", &s, kAtEmptyPath);
  if (!result && (p->dev != s.st_dev || p->ino != s.st_ino)) result = fail(kENOENT);
  if (!result) result = change_directory(opened);
  if (fd == -1) close_quietly(opened);
  return result;
}

// The end of a node's path, before the slash if it ends with one ("/").
size_t append_at(const Entry* p) { return p->path[p->pathlen - 1] == '/' ? p->pathlen - 1 : p->pathlen; }

// The entries of the current directory: for fts_children (kChildren; kNames, their names only) or
// for fts_read, which goes down into it.
enum class Build { kChildren, kNames, kRead };
Entry* build(Tree* t, Build type) {
  Entry* cur = t->cur;
  Dir* d = open_directory(cur->accpath);
  if (!d) {
    if (type == Build::kRead) {
      cur->info = kDnr;
      cur->error = error_number();
    }
    return nullptr;
  }
  // Without stat: names only, or, for a physical walk, whatever its type says is no directory.
  const bool stats = type != Build::kNames;
  const bool by_type = t->has(kNoStat) && t->has(kPhysical);

  bool descended = false;
  if (stats) {
    if (safe_chdir(t, cur, directory_descriptor(d), nullptr)) {
      if (type == Build::kRead) cur->error = error_number();
      cur->flags |= kDontChdir;
      close_directory(d);
      d = nullptr;
    } else {
      descended = true;
    }
  }

  size_t length = append_at(cur);
  if (t->has(kNoChdir)) t->path[length] = '/';
  ++length;
  size_t room = t->pathlen - length;
  const int level = cur->level < kMaxLevel ? cur->level + 1 : cur->level;
  auto stop = [&](int error, Entry* p, Entry* head) -> Entry* {
    std::free(p);
    free_list(head);
    close_directory(d);
    cur->info = kErr;
    t->options |= kStop;
    set_errno(error);
    return nullptr;
  };

  Entry *head = nullptr, *tail = nullptr;
  int count = 0;
  bool moved = false;
  while (const LinuxDirent* e = d ? read_directory(d) : nullptr) {
    if (!t->has(kSeeDot) && is_dot(e->d_name)) continue;
    const size_t namelen = std::strlen(e->d_name);
    Entry* p = new_entry(t, e->d_name, namelen);
    if (!p) return stop(error_number(), nullptr, head);
    if (namelen >= room) {
      const char* before = t->path;
      if (!grow_path(t, namelen + length + 1)) return stop(error_number(), p, head);
      if (before != t->path) {
        moved = true;
      }
      room = t->pathlen - length;
    }
    p->level = int16_t(level);
    p->parent = cur;
    p->pathlen = length + namelen;
    if (!stats || (by_type && e->d_type != 4 && e->d_type != 0)) {  // DT_DIR, DT_UNKNOWN
      p->accpath = t->has(kNoChdir) ? p->path : p->name;
      p->info = kNsok;
    } else if (t->has(kNoChdir)) {
      p->accpath = p->path;
      std::memcpy(t->path + length, p->name, p->namelen + 1);
      p->info = look(t, p, false, directory_descriptor(d));
    } else {
      p->accpath = p->name;
      p->info = look(t, p, false, -1);
    }
    if (tail) tail->link = p;
    else head = p;
    tail = p;
    ++count;
  }
  if (d) close_directory(d);

  if (moved) adjust_paths(t, head);
  if (t->has(kNoChdir)) t->path[length == t->pathlen || !count ? length - 1 : length] = '\0';

  if (descended && (type == Build::kChildren || !count) &&
      (cur->level == kRootLevel ? failed_chdir(t, t->rfd) : safe_chdir(t, cur->parent, -1, "..") != 0)) {
    cur->info = kErr;
    t->options |= kStop;
    free_list(head);
    return nullptr;
  }
  if (!count) {
    if (type == Build::kRead) cur->info = kDp;
    return nullptr;
  }
  return t->compare && count > 1 ? sorted(t, head, count) : head;
}

// The next root's path, and what follows its last slash as its name.
void load_root(Tree* t, Entry* p) {
  p->pathlen = p->namelen;
  std::memcpy(t->path, p->name, p->namelen + 1);
  const char* slash = std::strrchr(p->name, '/');
  if (slash && (slash != p->name || slash[1])) {
    p->namelen = std::strlen(slash + 1);
    std::memmove(p->name, slash + 1, p->namelen + 1);
  }
  p->accpath = p->path = t->path;
  t->dev = p->dev;
}

Tree* open_tree(char* const* paths, int options, CompareEntries compare) {
  if (!*paths) return set_errno(kEINVAL), nullptr;
  auto* t = static_cast<Tree*>(std::calloc(1, sizeof(Tree)));
  if (!t) return set_errno(kENOMEM), nullptr;
  t->compare = compare;
  t->options = options | (options & kLogical ? kNoChdir : 0);
  size_t longest = 4096;  // PATH_MAX
  for (char* const* path = paths; *path; ++path) longest = std::max(longest, std::strlen(*path) + 1);
  Entry *parent = nullptr, *root = nullptr, *last = nullptr;
  int count = 0;
  auto give_up = [&]() -> Tree* {
    const int saved = error_number();
    free_list(root);
    std::free(parent);
    std::free(t->path);
    std::free(t);
    set_errno(saved);
    return nullptr;
  };
  if (!grow_path(t, longest)) return give_up();
  if (!(parent = new_entry(t, "", 0))) return give_up();
  parent->level = kRootParentLevel;
  for (char* const* path = paths; *path; ++path, ++count) {
    Entry* p = new_entry(t, *path, std::strlen(*path));
    if (!p) return give_up();
    p->level = kRootLevel;
    p->parent = parent;
    p->accpath = p->name;
    p->info = look(t, p, t->has(kComFollow), -1);
    if (t->has(kForFtw) && p->info == kNs) {
      std::free(p);
      return give_up();
    }
    if (p->info == kDot) p->info = kD;  // "." and ".." given are directories
    if (compare) {
      p->link = root;
      root = p;
    } else {
      (last ? last->link : root) = p;
      last = p;
    }
  }
  if (compare && count > 1) root = sorted(t, root, count);
  // As if the node before the roots had just been read.
  if (!(t->cur = new_entry(t, "", 0))) return give_up();
  t->cur->link = root;
  t->cur->info = kInit;
  if (!t->has(kNoChdir) && (t->rfd = open_here()) == -1) t->options |= kNoChdir;
  return t;
}

Tree* AA_SYSV bi_fts_open(char* const* paths, int options, CompareEntries compare) {
  if (options & ~kOptionMask) return set_errno(kEINVAL), nullptr;
  return open_tree(paths, options, compare);
}
Tree* AA_SYSV arm64_fts_open(char* const* paths, int options, CompareEntries compare) {
  if (options & ~kOptionMask) return set_errno(kEINVAL), nullptr;
  return open_tree(paths, options | kArm64Stat, compare);
}

int AA_SYSV bi_fts_close(Tree* t) {
  if (t->cur) {
    Entry* p = t->cur;
    while (p->level >= kRootLevel) {
      Entry* gone = p;
      p = p->link ? p->link : p->parent;
      std::free(gone);
    }
    std::free(p);
  }
  const int back = t->has(kNoChdir) ? -1 : t->rfd;
  free_list(t->child);
  std::free(t->array);
  std::free(t->path);
  std::free(t);
  if (back == -1) return 0;
  const int result = change_directory(back);
  close_quietly(back);
  return result;
}

// FTS_FOLLOW on a link: its target; a directory is entered from here, to come back here.
void follow_link(Tree* t, Entry* p) {
  p->info = look(t, p, true, -1);
  if (p->info != kD || t->has(kNoChdir)) return;
  if ((p->symfd = open_here()) == -1) {
    p->error = error_number();
    p->info = kErr;
  } else {
    p->flags |= kSymFollow;
  }
}

Entry* enter(Tree* t, Entry* p) {  // the node to return, its name after its parent's path
  char* end = t->path + append_at(p->parent);
  *end++ = '/';
  std::memmove(end, p->name, p->namelen + 1);
  return t->cur = p;
}

Entry* AA_SYSV bi_fts_read(Tree* t) {
  if (!t->cur || t->has(kStop)) return nullptr;
  Entry* p = t->cur;
  const uint16_t instruction = std::exchange(p->instr, uint16_t(kNoInstruction));
  if (instruction == kAgain) {
    p->info = look(t, p, false, -1);
    return p;
  }
  if (instruction == kFollow && (p->info == kSl || p->info == kSlNone)) {
    follow_link(t, p);
    return p;
  }

  if (p->info == kD) {  // before its entries
    if (instruction == kSkip || (t->has(kXdev) && p->dev != t->dev)) {
      if (p->flags & kSymFollow) fd_close(p->symfd);
      free_list(std::exchange(t->child, nullptr));
      p->info = kDp;
      return p;
    }
    if (t->child && t->has(kNameOnly)) {  // names were enough for fts_children
      t->options &= ~kNameOnly;
      free_list(std::exchange(t->child, nullptr));
    }
    if (t->child) {
      if (safe_chdir(t, p, -1, p->accpath)) {
        p->error = error_number();
        p->flags |= kDontChdir;
        for (Entry* q = t->child; q; q = q->link) q->accpath = q->parent->accpath;
      }
    } else if (!(t->child = build(t, Build::kRead))) {
      return t->has(kStop) ? nullptr : p;
    }
    return enter(t, std::exchange(t->child, nullptr));
  }

  while (p->link) {  // the next one here
    Entry* gone = p;
    p = p->link;
    std::free(gone);
    if (p->level == kRootLevel) {
      t->cur = p;
      if (failed_chdir(t, t->rfd)) {
        t->options |= kStop;
        return nullptr;
      }
      load_root(t, p);
      return p;
    }
    if (p->instr == kSkip) continue;
    if (p->instr == kFollow) {
      follow_link(t, p);
      p->instr = kNoInstruction;
    }
    return enter(t, p);
  }

  Entry* gone = p;  // or back in the parent
  p = p->parent;
  std::free(gone);
  if (p->level == kRootParentLevel) {
    std::free(p);
    set_errno(0);  // the end, not an error
    return t->cur = nullptr;
  }
  t->path[p->pathlen] = '\0';
  t->cur = p;
  bool lost = false;
  if (p->level == kRootLevel) {
    lost = failed_chdir(t, t->rfd);
  } else if (p->flags & kSymFollow) {
    lost = failed_chdir(t, p->symfd);
    close_quietly(p->symfd);
  } else if (!(p->flags & kDontChdir)) {
    lost = safe_chdir(t, p->parent, -1, "..") != 0;
  }
  if (lost) {
    t->options |= kStop;
    return nullptr;
  }
  p->info = p->error ? kErr : kDp;
  return p;
}

int AA_SYSV bi_fts_set(Tree*, Entry* p, int instruction) {
  if (instruction < 0 || instruction > kSkip) return set_errno(kEINVAL), 1;
  p->instr = uint16_t(instruction);
  return 0;
}

Entry* AA_SYSV bi_fts_children(Tree* t, int options) {
  if (options && options != kNameOnly) return set_errno(kEINVAL), nullptr;
  Entry* p = t->cur;
  set_errno(0);  // an empty directory is no error
  if (t->has(kStop) || !p) return nullptr;
  if (p->info == kInit) return p->link;
  if (p->info != kD) return nullptr;
  free_list(std::exchange(t->child, nullptr));
  if (options) t->options |= kNameOnly;
  const Build type = options ? Build::kNames : Build::kChildren;
  if (p->level != kRootLevel || p->accpath[0] == '/' || t->has(kNoChdir)) return t->child = build(t, type);
  // Before fts_read's own chdir to a relative root: back to where the caller is.
  const int here = open_here();
  if (here == -1) return nullptr;
  t->child = build(t, type);
  const int back = change_directory(here);
  close_quietly(here);
  return back ? nullptr : t->child;
}

// --- ftw and nftw --------------------------------------------------------------------------------------

struct Position {  // struct FTW
  int base, level;
};
using Visit = int(AA_SYSV*)(const char*, const void*, int);
using VisitAt = int(AA_SYSV*)(const char*, const void*, int, Position*);
enum Type { kFtwF, kFtwD, kFtwDnr, kFtwDp, kFtwNs, kFtwSl, kFtwSln };
constexpr int kFtwPhys = 1, kFtwMount = 2, kFtwDepth = 4, kFtwChdir = 8;

int walk(const char* path, Visit visit, VisitAt visit_at, int descriptors, int flags, int layout) {
  if (descriptors < 1) return fail(kEINVAL);
  int options = kLogical | kComFollow | kNoChdir;
  if (visit_at) {
    options = kComFollow | (flags & kFtwPhys ? kPhysical : kLogical);
    if (!(flags & kFtwChdir)) options |= kNoChdir;
    if (flags & kFtwMount) options |= kXdev;
  }
  const bool after = flags & kFtwDepth;
  char* const paths[2] = {const_cast<char*>(path), nullptr};
  Tree* t = open_tree(paths, options | kForFtw | layout, nullptr);
  if (!t) return -1;
  int result = 0;
  LinuxStat ignored;
  while (const Entry* p = result == 0 ? bi_fts_read(t) : nullptr) {
    int type = kFtwF;
    switch (p->info) {
      case kD:
        // Reported by kDp instead, or by kDnr when it cannot be read.
        if (after || stat_at(kAtFdCwd, p->path, &ignored, 0)) continue;
        type = kFtwD;
        break;
      case kDc: continue;  // POSIX: not reported
      case kDnr: type = kFtwDnr; break;
      case kDp:
        if (!after) continue;
        type = kFtwDp;
        break;
      case kF: case kDefault: break;
      case kNs: case kNsok: type = kFtwNs; break;
      case kSl: type = kFtwSl; break;
      case kSlNone: type = visit_at ? kFtwSln : kFtwNs; break;
      default: result = -1; continue;
    }
    if (visit_at) {
      Position at{int(p->pathlen - p->namelen), p->level};
      result = visit_at(p->path, p->statp, type, &at);
    } else {
      result = visit(p->path, p->statp, type);
    }
  }
  const int saved = error_number();
  if (bi_fts_close(t) && result == 0) return -1;
  set_errno(saved);
  return result;
}

int AA_SYSV bi_ftw(const char* path, Visit visit, int descriptors) { return walk(path, visit, nullptr, descriptors, 0, 0); }
int AA_SYSV bi_nftw(const char* path, VisitAt visit, int descriptors, int flags) {
  return walk(path, nullptr, visit, descriptors, flags, 0);
}
int AA_SYSV arm64_ftw(const char* path, Visit visit, int descriptors) {
  return walk(path, visit, nullptr, descriptors, 0, kArm64Stat);
}
int AA_SYSV arm64_nftw(const char* path, VisitAt visit, int descriptors, int flags) {
  return walk(path, nullptr, visit, descriptors, flags, kArm64Stat);
}

}  // namespace

void* arm64_file_tree_function(std::string_view name) {
  if (name == "fts_open") return addr(&arm64_fts_open);
  if (name == "ftw" || name == "ftw64") return addr(&arm64_ftw);
  if (name == "nftw" || name == "nftw64") return addr(&arm64_nftw);
  return nullptr;
}

void add_file_tree(Table& t) {
  t["fts_open"] = addr(&bi_fts_open);
  t["fts_close"] = addr(&bi_fts_close);
  t["fts_read"] = addr(&bi_fts_read);
  t["fts_set"] = addr(&bi_fts_set);
  t["fts_children"] = addr(&bi_fts_children);
  t["ftw"] = t["ftw64"] = addr(&bi_ftw);
  t["nftw"] = t["nftw64"] = addr(&bi_nftw);
}

}  // namespace aa::bionic
