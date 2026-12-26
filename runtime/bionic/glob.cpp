// glob.h: the names that match a pattern, the algorithm of bionic's glob (FreeBSD's, glob.c): braces,
// then ~, then one directory read for each part of the pattern with a wildcard. Names are compared by
// characters (UTF-8); the paths found keep the bytes of the names.

#include <cstdint>
#include <cstdlib>
#include <cstring>
#include <string>
#include <string_view>
#include <utility>

#include "bionic/files.h"
#include "bionic/internal.h"
#include "bionic/users.h"

namespace aa::bionic {

namespace {

struct Glob {  // glob_t
  size_t pathc, matchc, offs;
  int flags;
  char** pathv;
  int(AA_SYSV* on_error)(const char* path, int error);
  void(AA_SYSV* close)(void*);
  LinuxDirent*(AA_SYSV* read)(void*);
  void*(AA_SYSV* open)(const char*);
  int(AA_SYSV* lstat)(const char*, void*);
  int(AA_SYSV* stat)(const char*, void*);
};
static_assert(sizeof(Glob) == 88);

constexpr int kAppend = 1, kDoOffs = 2, kErr = 4, kMark = 8, kNoCheck = 0x10, kNoSort = 0x20, kAltDirFunc = 0x40, kBrace = 0x80,
              kMagChar = 0x100, kNoMagic = 0x200, kTilde = 0x800, kLimit = 0x1000, kNoEscape = 0x2000;
constexpr int kNoSpace = -1, kAborted = -2, kNoMatch = -3;
constexpr size_t kMaxPath = 4096;  // MAXPATHLEN
// With GLOB_LIMIT.
constexpr size_t kLimitBrace = 128, kLimitPath = 65536, kLimitReaddir = 16384, kLimitStat = 1024, kLimitString = 131072;

// A pattern: its characters, some protected by a backslash, the wildcards marked once recognised.
using Pattern = std::u32string;
using PatternView = std::u32string_view;
constexpr char32_t kProtected = 0x40000000, kWild = 0x80000000;
constexpr char32_t kAll = kWild | U'*', kOne = kWild | U'?', kSet = kWild | U'[', kNot = kWild | U'!', kRange = kWild | U'-',
                   kEnd = kWild | U']';
constexpr char32_t plain(char32_t c) { return c & ~(kProtected | kWild); }
bool is_wild(char32_t c) { return c & kWild; }
bool is_slash(char32_t c) { return (c & ~kProtected) == U'/'; }

// The character at the start of `s` (not empty), whose length `used` receives; 0 for invalid UTF-8.
char32_t decode(std::string_view s, size_t* used) {
  const uint8_t lead = uint8_t(s[0]);
  const size_t n = lead < 0x80 ? 1 : lead >= 0xc2 && lead < 0xe0 ? 2 : (lead & 0xf0) == 0xe0 ? 3 : lead >= 0xf0 && lead < 0xf5 ? 4 : 0;
  *used = n;
  if (n == 1) return lead;
  if (!n || s.size() < n) return *used = 0;
  char32_t c = lead & (0x7f >> n);
  for (size_t i = 1; i < n; ++i) {
    if ((uint8_t(s[i]) & 0xc0) != 0x80) return *used = 0;
    c = (c << 6) | (uint8_t(s[i]) & 0x3f);
  }
  constexpr char32_t kSmallest[] = {0, 0, 0x80, 0x800, 0x10000};
  if (c < kSmallest[n] || c > 0x10ffff || (c >= 0xd800 && c < 0xe000)) return *used = 0;
  return c;
}
void encode(char32_t c, std::string& out) {
  c = plain(c);
  if (c < 0x80) {
    out += char(c);
  } else if (c < 0x800) {
    out += char(0xc0 | (c >> 6));
    out += char(0x80 | (c & 0x3f));
  } else if (c < 0x10000) {
    out += char(0xe0 | (c >> 12));
    out += char(0x80 | ((c >> 6) & 0x3f));
    out += char(0x80 | (c & 0x3f));
  } else {
    out += char(0xf0 | (c >> 18));
    out += char(0x80 | ((c >> 12) & 0x3f));
    out += char(0x80 | ((c >> 6) & 0x3f));
    out += char(0x80 | (c & 0x3f));
  }
}
std::string encode(PatternView p) {
  std::string out;
  for (const char32_t c : p) encode(c, out);
  return out;
}
Pattern characters(std::string_view name) {  // a byte that is not UTF-8 is a character of its own
  Pattern out;
  while (!name.empty()) {
    size_t used;
    char32_t c = decode(name, &used);
    if (!used) c = uint8_t(name[0]), used = 1;
    out += c;
    name.remove_prefix(used);
  }
  return out;
}

// Whether a name matches a pattern up to `end` (a set, which may hold a slash, can close after it):
// each * first takes nothing, then one more character
// each time what follows does not match.
bool matches(PatternView name, PatternView pattern, size_t end) {
  size_t n = 0, p = 0, retry_name = 0, retry_pattern = 0;
  bool star = false;
  for (;;) {
    bool failed = false;
    while (p < end && !failed) {
      const char32_t c = pattern[p++];
      if (c == kAll) {
        if (p == end) return true;
        if (n == name.size()) return false;
        star = true;
        retry_name = n + 1;
        retry_pattern = p - 1;
      } else if (n == name.size()) {
        failed = true;
      } else if (c == kOne) {
        ++n;
      } else if (c == kSet) {
        const char32_t k = name[n++];
        const bool negated = pattern[p] == kNot;
        if (negated) ++p;
        bool found = false;
        for (char32_t low; (low = pattern[p++]) != kEnd;) {
          if (pattern[p] == kRange) {
            found = found || (low <= k && k <= pattern[p + 1]);
            p += 2;
          } else {
            found = found || low == k;
          }
        }
        failed = found == negated;
      } else {
        failed = name[n++] != c;
      }
    }
    if (!failed && n == name.size()) return true;
    if (!star) return false;
    p = retry_pattern;
    n = retry_name;
  }
}

class Search {
 public:
  Search(Glob* g, const char* pattern, StatLayout layout) : g_(g), original_(pattern), layout_(layout) {}

  int run(int flags) {
    if (flags & kLimit) limit_path_ = g_->matchc ? g_->matchc : kLimitPath;
    g_->flags = flags & ~kMagChar;
    g_->matchc = 0;
    Pattern pattern;
    for (std::string_view left = original_; !left.empty();) {
      char32_t mark = 0;
      if (!(flags & kNoEscape) && left[0] == '\\') {
        left.remove_prefix(1);
        if (left.empty()) {
          pattern += U'\\';
          break;
        }
        mark = kProtected;
      }
      size_t used;
      const char32_t c = decode(left, &used);
      if (!used) return no_match();
      pattern += c | mark;
      left.remove_prefix(used);
    }
    if (pattern.size() >= kMaxPath) return no_match();
    const size_t before = g_->pathc;
    int result;
    if (!(flags & kBrace)) {
      result = expand(pattern);
    } else if (pattern == U"{}") {  // for find(1), as csh
      if (over(braces_, kLimitBrace)) return too_big();
      result = expand(pattern);
    } else {
      result = expand_braces(pattern);
    }
    if (result) return result;
    if (g_->pathc == before) return no_match();
    if (!(flags & kNoSort)) {
      sort_items(g_->pathv + g_->offs + before, g_->pathc - before, sizeof(char*), &by_name);
    }
    return 0;
  }

 private:
  bool limited() const { return g_->flags & kLimit; }
  bool over(size_t& count, size_t limit) const { return limited() && count++ >= limit; }
  static int too_big() { return set_errno(vfs::kE2BIG), kNoSpace; }
  static int AA_SYSV by_name(const void* a, const void* b) {  // strcoll, in the C locale
    return std::strcmp(*static_cast<char* const*>(a), *static_cast<char* const*>(b));
  }

  int no_match() {
    if ((g_->flags & kNoCheck) || ((g_->flags & kNoMagic) && !(g_->flags & kMagChar))) return add(original_);
    return kNoMatch;
  }
  int aborted(const std::string& path, int error) const {
    return (g_->on_error && g_->on_error(path.c_str(), error)) || (g_->flags & kErr) ? kAborted : 0;
  }

  // One more path at the end of gl_pathv, which starts with gl_offs null pointers.
  int add(std::string_view path) {
    if (limited() && g_->matchc > limit_path_) return too_big();
    const size_t length = g_->offs + g_->pathc;
    auto** list = static_cast<char**>(reallocate(g_->pathv, (length + 2) * sizeof(char*)));
    if (!list) return kNoSpace;
    if (!g_->pathv) {
      for (size_t i = 0; i < g_->offs; ++i) list[i] = nullptr;
    }
    g_->pathv = list;
    list[length] = nullptr;
    auto* copy = static_cast<char*>(allocate(path.size() + 1));
    if (!copy) return kNoSpace;
    std::memcpy(copy, path.data(), path.size());
    copy[path.size()] = '\0';
    strings_ += path.size() + 1;
    if (limited() && strings_ >= kLimitString) {
      std::free(copy);
      return too_big();
    }
    list[length] = copy;
    list[length + 1] = nullptr;
    ++g_->pathc;
    return 0;
  }

  // The end of a [set] opened at `at` when it is closed (braces inside do not count), else `at`.
  static size_t skip_set(PatternView p, size_t at) {
    const size_t end = p.find(U']', at + 1);
    return end == PatternView::npos ? at : end;
  }
  // {a,b}: the pattern with each of them in turn, the first brace first.
  int expand_braces(const Pattern& pattern) {
    const size_t open = pattern.find(U'{');
    if (open == Pattern::npos) return expand(pattern);
    if (over(braces_, kLimitBrace)) return too_big();
    size_t close = open + 1;
    int depth = 0;
    for (; close < pattern.size(); ++close) {
      const char32_t c = pattern[close];
      if (c == U'[') close = skip_set(pattern, close);
      else if (c == U'{') ++depth;
      else if (c == U'}' && depth-- == 0) break;
    }
    if (close >= pattern.size()) return expand(pattern);  // never closed
    depth = 0;
    for (size_t at = open + 1, start = at; at <= close; ++at) {
      const char32_t c = pattern[at];
      if (c == U'[') {
        at = skip_set(pattern, at);
      } else if (c == U'{') {
        ++depth;
      } else if (c == U'}' && depth) {
        --depth;
      } else if (c == U'}' || (c == U',' && !depth)) {
        if (const int error = expand_braces(pattern.substr(0, open) + pattern.substr(start, at - start) + pattern.substr(close + 1))) {
          return error;
        }
        start = at + 1;
      }
    }
    return 0;
  }

  // GLOB_TILDE: ~ is $HOME (the user's directory without it), ~name the directory of a user; false
  // when the path is too long.
  bool expand_home(Pattern& pattern) const {
    if (!(g_->flags & kTilde) || pattern.empty() || pattern[0] != U'~') return true;
    size_t end = 1;
    while (end < pattern.size() && !is_slash(pattern[end])) ++end;
    std::string home;
    if (end == 1) {
      if (const auto value = environment_value("HOME")) home = *value;
      else if (const auto user = user_by_id(uint32_t(process().uid))) home = user->dir;
      else return true;
    } else {
      const auto user = user_by_name(encode(PatternView(pattern).substr(1, end - 1)));
      if (!user) return true;
      home = user->dir;
    }
    Pattern expanded = characters(home);
    for (char32_t& c : expanded) c |= kProtected;
    pattern = expanded + pattern.substr(end);
    return pattern.size() < kMaxPath;
  }

  // The wildcards of a pattern recognised, then its matches.
  int expand(Pattern pattern) {
    if (!expand_home(pattern)) return too_big();
    Pattern out;
    for (size_t i = 0; i < pattern.size();) {
      char32_t c = pattern[i++];
      if (c == U'[') {
        const bool negated = i < pattern.size() && pattern[i] == U'!';
        const size_t first = i + (negated ? 1 : 0);
        // A set has at least one character, which may be a ].
        if (first >= pattern.size() || pattern.find(U']', first + 1) == Pattern::npos) {
          out += U'[';
          continue;
        }
        out += kSet;
        if (negated) out += kNot;
        i = first;
        c = pattern[i++];
        do {
          out += plain(c);
          if (i + 1 < pattern.size() && pattern[i] == U'-' && pattern[i + 1] != U']') {
            out += kRange;
            out += plain(pattern[i + 1]);
            i += 2;
          }
        } while (i < pattern.size() && (c = pattern[i++]) != U']');
        out += kEnd;
        g_->flags |= kMagChar;
      } else if (c == U'?') {
        g_->flags |= kMagChar;
        out += kOne;
      } else if (c == U'*') {
        g_->flags |= kMagChar;
        if (out.empty() || out.back() != kAll) out += kAll;
      } else {
        out += plain(c);
      }
    }
    return out.empty() ? 0 : find(std::string(), out);
  }

  // The type of a file (S_IFMT), through the caller's functions with GLOB_ALTDIRFUNC; 0 for none.
  uint32_t type_of(const std::string& path, bool follow) const {
    LinuxStat s{};
    if (g_->flags & kAltDirFunc) {
      if ((follow ? g_->stat : g_->lstat)(path.c_str(), &s)) return 0;
      uint32_t mode;
      const size_t at = layout_ == StatLayout::kArm64 ? offsetof(Arm64Stat, st_mode) : offsetof(LinuxStat, st_mode);
      std::memcpy(&mode, reinterpret_cast<const char*>(&s) + at, sizeof mode);
      return mode & 0170000;
    }
    return stat_at(kAtFdCwd, path.c_str(), &s, follow ? 0 : kAtSymlinkNoFollow) ? 0 : s.st_mode & 0170000;
  }

  // What matches `pattern` after `path`, whose parts without a wildcard are taken as they are.
  int find(std::string path, PatternView pattern) {
    constexpr uint32_t kDirectory = 0040000, kLink = 0120000;
    while (!pattern.empty()) {
      size_t end = 0;
      bool wild = false;
      for (; end < pattern.size() && !is_slash(pattern[end]); ++end) wild = wild || is_wild(pattern[end]);
      if (wild) return find_in(path, pattern, end);
      while (end < pattern.size() && is_slash(pattern[end])) ++end;
      path += encode(pattern.substr(0, end));
      if (path.size() >= kMaxPath) return too_big();
      pattern.remove_prefix(end);
    }
    const uint32_t type = type_of(path, false);
    if (!type) return 0;
    if (over(stats_, kLimitStat)) return too_big();
    if ((g_->flags & kMark) && path.back() != '/' &&
        (type == kDirectory || (type == kLink && type_of(path, true) == kDirectory))) {
      path += '/';
    }
    ++g_->matchc;
    return add(path);
  }

  // The names of the directory `path` that match `pattern` up to `end`, each then followed by the rest.
  int find_in(const std::string& path, PatternView pattern, size_t end) {
    const bool theirs = g_->flags & kAltDirFunc;
    const int saved = error_number();
    set_errno(0);
    const char* directory = path.empty() ? "." : path.c_str();
    void* d = theirs ? g_->open(directory) : open_directory(directory);
    if (!d) {
      if (error_number() == kENOENT || error_number() == kENOTDIR) return 0;
      const int result = aborted(path, error_number());
      if (!error_number()) set_errno(saved);
      return result;
    }
    int result = 0;
    const LinuxDirent* e;
    set_errno(0);
    while ((e = theirs ? g_->read(d) : read_directory(static_cast<Dir*>(d)))) {
      if (over(reads_, kLimitReaddir)) {
        result = too_big();
        break;
      }
      const std::string_view name = e->d_name;
      if (name.starts_with('.') && pattern[0] != U'.') {  // hidden, unless the pattern says so
        set_errno(0);
        continue;
      }
      const bool long_path = path.size() + name.size() >= kMaxPath;
      if (long_path && (result = aborted(path, kENAMETOOLONG))) {
        set_errno(kENAMETOOLONG);
        break;
      }
      if (long_path || !matches(characters(name), pattern, end)) {
        set_errno(0);
        continue;
      }
      if (!error_number()) set_errno(saved);
      if ((result = find(path + std::string(name), pattern.substr(end)))) break;
      set_errno(0);
    }
    const int error = error_number();
    if (theirs) g_->close(d);
    else close_directory(static_cast<Dir*>(d));
    set_errno(error);
    if (result) return result;
    if (!e && error && (result = aborted(path, error))) return result;
    if (!error_number()) set_errno(saved);
    return 0;
  }

  Glob* g_;
  std::string_view original_;
  StatLayout layout_;
  size_t limit_path_ = 0, braces_ = 0, reads_ = 0, stats_ = 0, strings_ = 0;
};

int search(const char* pattern, int flags, int(AA_SYSV* on_error)(const char*, int), Glob* g, StatLayout layout) {
  if (!(flags & kAppend)) {
    g->pathc = 0;
    g->pathv = nullptr;
    if (!(flags & kDoOffs)) g->offs = 0;
  }
  g->on_error = on_error;
  return Search(g, pattern, layout).run(flags);
}
int AA_SYSV bi_glob(const char* pattern, int flags, int(AA_SYSV* on_error)(const char*, int), Glob* g) {
  return search(pattern, flags, on_error, g, StatLayout::kX86);
}
int AA_SYSV arm64_glob(const char* pattern, int flags, int(AA_SYSV* on_error)(const char*, int), Glob* g) {
  return search(pattern, flags, on_error, g, StatLayout::kArm64);
}
void AA_SYSV bi_globfree(Glob* g) {
  if (!g->pathv) return;
  for (size_t i = 0; i < g->pathc; ++i) std::free(g->pathv[g->offs + i]);
  std::free(std::exchange(g->pathv, nullptr));
}

}  // namespace

void* arm64_glob_function(std::string_view name) { return name == "glob" ? addr(&arm64_glob) : nullptr; }

void add_glob(Table& t) {
  t["glob"] = addr(&bi_glob);
  t["globfree"] = addr(&bi_globfree);
}

}  // namespace aa::bionic
