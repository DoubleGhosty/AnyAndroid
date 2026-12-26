// string.h, strings.h and ctype.h, with bionic's FORTIFY variants (libc/bionic/fortify.cpp at
// android-17.0.0_r1: same checks, same messages). The C locale only: ctype answers for ASCII and
// 0 for everything else, as bionic's.

#include <cctype>
#include <cstdio>
#include <cstring>
#include <string>

#include "bionic/internal.h"

namespace aa::bionic {

namespace {

// A host function whose signature means the same to the .so (no long, no va_list).

void check_access(const char* fn, const char* action, size_t claim, size_t actual) {
  if (claim > actual) {
    fortify_fatal(std::string(fn) + ": prevented " + std::to_string(claim) + "-byte " + action + " " +
                  std::to_string(actual) + "-byte buffer");
  }
}

void* memrchr_impl(const void* s, int c, size_t n) {
  const unsigned char* p = static_cast<const unsigned char*>(s);
  while (n--) {
    if (p[n] == static_cast<unsigned char>(c)) return const_cast<unsigned char*>(p + n);
  }
  return nullptr;
}

size_t strlcpy_impl(char* dst, const char* src, size_t size) {
  size_t len = std::strlen(src);
  if (size) {
    size_t n = len < size - 1 ? len : size - 1;
    std::memcpy(dst, src, n);
    dst[n] = '\0';
  }
  return len;
}

size_t strlcat_impl(char* dst, const char* src, size_t size) {
  size_t d = strnlen(dst, size);
  if (d == size) return size + std::strlen(src);
  return d + strlcpy_impl(dst + d, src, size - d);
}

int lower(int c) { return c >= 'A' && c <= 'Z' ? c + 32 : c; }

int AA_SYSV bi_strcasecmp(const char* a, const char* b) {
  for (;; ++a, ++b) {
    int d = lower(static_cast<unsigned char>(*a)) - lower(static_cast<unsigned char>(*b));
    if (d || !*a) return d;
  }
}
int AA_SYSV bi_strncasecmp(const char* a, const char* b, size_t n) {
  for (; n; --n, ++a, ++b) {
    int d = lower(static_cast<unsigned char>(*a)) - lower(static_cast<unsigned char>(*b));
    if (d || !*a) return d;
  }
  return 0;
}

char* AA_SYSV bi_strdup(const char* s) {
  size_t n = std::strlen(s) + 1;
  char* p = static_cast<char*>(allocate(n));
  if (p) std::memcpy(p, s, n);
  return p;
}
char* AA_SYSV bi_strndup(const char* s, size_t max) {
  size_t n = strnlen(s, max);
  char* p = static_cast<char*>(allocate(n + 1));
  if (p) {
    std::memcpy(p, s, n);
    p[n] = '\0';
  }
  return p;
}

char* AA_SYSV bi_strtok_r(char* s, const char* delim, char** save) {
  if (!s) s = *save;
  if (!s) return nullptr;
  s += std::strspn(s, delim);
  if (!*s) {
    *save = nullptr;
    return nullptr;
  }
  char* end = s + std::strcspn(s, delim);
  if (*end) {
    *end = '\0';
    *save = end + 1;
  } else {
    *save = nullptr;
  }
  return s;
}

char* AA_SYSV bi_strsep(char** sp, const char* delim) {
  char* s = *sp;
  if (!s) return nullptr;
  char* end = s + std::strcspn(s, delim);
  if (*end) {
    *end = '\0';
    *sp = end + 1;
  } else {
    *sp = nullptr;
  }
  return s;
}

char* AA_SYSV bi_stpcpy(char* dst, const char* src) {
  size_t n = std::strlen(src);
  std::memcpy(dst, src, n + 1);
  return dst + n;
}

char* AA_SYSV bi_stpncpy(char* dst, const char* src, size_t n) {
  const size_t length = strnlen(src, n);
  std::memcpy(dst, src, length);
  std::memset(dst + length, 0, n - length);
  return dst + length;
}
char* AA_SYSV bi_strchrnul(const char* s, int c) {
  while (*s && *s != static_cast<char>(c)) ++s;
  return const_cast<char*>(s);
}
// Copies up to and including the first `c`; past it, or null when it is not in the n bytes.
void* AA_SYSV bi_memccpy(void* dst, const void* src, int c, size_t n) {
  const void* found = std::memchr(src, c, n);
  if (found) n = size_t(static_cast<const char*>(found) - static_cast<const char*>(src)) + 1;
  std::memcpy(dst, src, n);
  return found ? static_cast<char*>(dst) + n : nullptr;
}
void* AA_SYSV bi_memset_explicit(void* dst, int c, size_t n) {
  std::memset(dst, c, n);
  __asm__ volatile("" : : "r"(dst) : "memory");  // never removed
  return dst;
}
void AA_SYSV bi_swab(const void* from, void* to, int64_t n) {
  const char* s = static_cast<const char*>(from);
  char* d = static_cast<char*>(to);
  for (; n > 1; n -= 2, s += 2, d += 2) {
    const char x = s[0], y = s[1];
    d[0] = y;
    d[1] = x;
  }
}
int AA_SYSV bi_ffs(int v) { return __builtin_ffs(v); }
int AA_SYSV bi_ffsl(int64_t v) { return __builtin_ffsll(v); }

void* AA_SYSV bi_mempcpy(void* dst, const void* src, size_t n) {
  std::memcpy(dst, src, n);
  return static_cast<char*>(dst) + n;
}

void* AA_SYSV bi_memmem(const void* hay, size_t hn, const void* needle, size_t nn) {
  if (!nn) return const_cast<void*>(hay);
  const char* h = static_cast<const char*>(hay);
  for (size_t i = 0; i + nn <= hn; ++i) {
    if (std::memcmp(h + i, needle, nn) == 0) return const_cast<char*>(h + i);
  }
  return nullptr;
}

const char* error_or_unknown(int e, char* buf, size_t size) {
  if (const char* t = error_text(e)) return t;
  std::snprintf(buf, size, "Unknown error %d", e);
  return buf;
}

char* AA_SYSV bi_strerror(int e) {
  thread_local char buf[32];
  return const_cast<char*>(error_or_unknown(e, buf, sizeof(buf)));
}

// POSIX strerror_r (bionic's strerror_r): 0, or ERANGE when the text did not fit.
int AA_SYSV bi_strerror_r(int e, char* out, size_t size) {
  char buf[32];
  const char* t = error_or_unknown(e, buf, sizeof(buf));
  return strlcpy_impl(out, t, size) >= size ? kERANGE : 0;
}

// The GNU one (__gnu_strerror_r): the text, copied into `out` as far as it fits.
char* AA_SYSV bi_gnu_strerror_r(int e, char* out, size_t size) {
  int saved = error_number();
  bi_strerror_r(e, out, size);
  error_number() = saved;
  return out;
}

void* AA_SYSV bi_memchr(const void* s, int c, size_t n) { return const_cast<void*>(std::memchr(s, c, n)); }
char* AA_SYSV bi_strchr(const char* s, int c) { return const_cast<char*>(std::strchr(s, c)); }
char* AA_SYSV bi_strrchr(const char* s, int c) { return const_cast<char*>(std::strrchr(s, c)); }
char* AA_SYSV bi_strstr(const char* h, const char* n) { return const_cast<char*>(std::strstr(h, n)); }
char* AA_SYSV bi_strcasestr(const char* h, const char* n) {
  const size_t length = std::strlen(n);
  for (; bi_strncasecmp(h, n, length) != 0; ++h) {
    if (!*h) return nullptr;
  }
  return const_cast<char*>(h);
}
// strtok: strtok_r whose place is the process's.
char* AA_SYSV bi_strtok(char* s, const char* delim) {
  static char* place = nullptr;
  return bi_strtok_r(s, delim, &place);
}
char* AA_SYSV bi_strpbrk(const char* s, const char* a) { return const_cast<char*>(std::strpbrk(s, a)); }

// --- FORTIFY ------------------------------------------------------------------------------------

void* AA_SYSV bi_memcpy_chk(void* dst, const void* src, size_t n, size_t dst_len) {
  check_access("memcpy", "write into", n, dst_len);
  return std::memcpy(dst, src, n);
}
void* AA_SYSV bi_memmove_chk(void* dst, const void* src, size_t n, size_t dst_len) {
  check_access("memmove", "write into", n, dst_len);
  return std::memmove(dst, src, n);
}
void* AA_SYSV bi_memset_chk(void* dst, int c, size_t n, size_t dst_len) {
  check_access("memset", "write into", n, dst_len);
  return std::memset(dst, c, n);
}
void* AA_SYSV bi_memchr_chk(const void* s, int c, size_t n, size_t len) {
  check_access("memchr", "read from", n, len);
  return const_cast<void*>(std::memchr(s, c, n));
}
void* AA_SYSV bi_memrchr_chk(const void* s, int c, size_t n, size_t len) {
  check_access("memrchr", "read from", n, len);
  return memrchr_impl(s, c, n);
}
size_t AA_SYSV bi_strlen_chk(const char* s, size_t len) {
  size_t n = std::strlen(s);
  if (n >= len) fortify_fatal("strlen: detected read past end of buffer");
  return n;
}
char* AA_SYSV bi_strcpy_chk(char* dst, const char* src, size_t dst_len) {
  size_t n = std::strlen(src) + 1;
  if (n > dst_len) fortify_fatal("strcpy: prevented write past end of " + std::to_string(dst_len) + "-byte buffer");
  return static_cast<char*>(std::memcpy(dst, src, n));
}
char* AA_SYSV bi_stpcpy_chk(char* dst, const char* src, size_t dst_len) {
  check_access("stpcpy", "write into", std::strlen(src) + 1, dst_len);
  return bi_stpcpy(dst, src);
}
char* AA_SYSV bi_strncpy_chk(char* dst, const char* src, size_t n, size_t dst_len) {
  check_access("strncpy", "write into", n, dst_len);
  return std::strncpy(dst, src, n);
}
// __strncpy_chk2 (FORTIFY with the source's size known): bionic checks the destination, then
// that the source's bytes read (its length + 1, at most n) fit in the source buffer.
char* AA_SYSV bi_strncpy_chk2(char* dst, const char* src, size_t n, size_t dst_len, size_t src_len) {
  check_access("strncpy", "write into", n, dst_len);
  if (n > src_len) {
    size_t slen = strnlen(src, src_len);
    if (slen >= src_len) {
      fortify_fatal("strncpy: detected read past end of " + std::to_string(src_len) + "-byte buffer");
    }
  }
  return std::strncpy(dst, src, n);
}
void* AA_SYSV bi_mempcpy_chk(void* dst, const void* src, size_t n, size_t dst_len) {
  if (n > size_t(INT64_MAX)) fortify_fatal("mempcpy: count " + std::to_string(n) + " > SSIZE_MAX");
  check_access("mempcpy", "write into", n, dst_len);
  return bi_mempcpy(dst, src, n);
}
char* AA_SYSV bi_stpncpy_chk(char* dst, const char* src, size_t n, size_t dst_len) {
  check_access("stpncpy", "write into", n, dst_len);
  return bi_stpncpy(dst, src, n);
}
// With the source's size known: the bytes read (its characters and the NUL, at most n) are within it.
char* AA_SYSV bi_stpncpy_chk2(char* dst, const char* src, size_t n, size_t dst_len, size_t src_len) {
  check_access("stpncpy", "write into", n, dst_len);
  if (n > src_len && strnlen(src, src_len) >= src_len) {
    fortify_fatal("stpncpy: detected read past end of " + std::to_string(src_len) + "-byte buffer");
  }
  return bi_stpncpy(dst, src, n);
}
char* AA_SYSV bi_strcat_chk(char* dst, const char* src, size_t dst_len) {
  size_t d = std::strlen(dst), s = std::strlen(src);
  if (d + s + 1 > dst_len) fortify_fatal("strcat: prevented write past end of " + std::to_string(dst_len) + "-byte buffer");
  std::memcpy(dst + d, src, s + 1);
  return dst;
}
char* AA_SYSV bi_strncat_chk(char* dst, const char* src, size_t len, size_t dst_size) {
  if (len == 0) return dst;
  size_t d = bi_strlen_chk(dst, dst_size);
  char* p = dst + d;
  dst_size -= d;
  while (*src) {
    *p++ = *src++;
    --len;
    --dst_size;
    if (dst_size == 0) fortify_fatal("strncat: prevented write past end of buffer");
    if (len == 0) break;
  }
  *p = '\0';
  return dst;
}
char* AA_SYSV bi_strchr_chk(const char* p, int ch, size_t len) {
  for (;; ++p, --len) {
    if (len == 0) fortify_fatal("strchr: prevented read past end of buffer");
    if (*p == static_cast<char>(ch)) return const_cast<char*>(p);
    if (*p == '\0') return nullptr;
  }
}
char* AA_SYSV bi_strrchr_chk(const char* p, int ch, size_t len) {
  for (const char* save = nullptr;; ++p, --len) {
    if (len == 0) fortify_fatal("strrchr: prevented read past end of buffer");
    if (*p == static_cast<char>(ch)) save = p;
    if (!*p) return const_cast<char*>(save);
  }
}
size_t AA_SYSV bi_strlcpy_chk(char* dst, const char* src, size_t size, size_t dst_len) {
  check_access("strlcpy", "write into", size, dst_len);
  return strlcpy_impl(dst, src, size);
}
size_t AA_SYSV bi_strlcat_chk(char* dst, const char* src, size_t size, size_t dst_len) {
  check_access("strlcat", "write into", size, dst_len);
  return strlcat_impl(dst, src, size);
}

// --- ctype (C locale) ---------------------------------------------------------------------------

int AA_SYSV bi_isalpha(int c) { return (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z'); }
int AA_SYSV bi_isdigit(int c) { return c >= '0' && c <= '9'; }
int AA_SYSV bi_isalnum(int c) { return bi_isalpha(c) || bi_isdigit(c); }
int AA_SYSV bi_isspace(int c) { return c == ' ' || (c >= '\t' && c <= '\r'); }
int AA_SYSV bi_isupper(int c) { return c >= 'A' && c <= 'Z'; }
int AA_SYSV bi_islower(int c) { return c >= 'a' && c <= 'z'; }
int AA_SYSV bi_isxdigit(int c) { return bi_isdigit(c) || (c >= 'a' && c <= 'f') || (c >= 'A' && c <= 'F'); }
int AA_SYSV bi_isprint(int c) { return c >= 0x20 && c < 0x7f; }
int AA_SYSV bi_isgraph(int c) { return c > 0x20 && c < 0x7f; }
int AA_SYSV bi_iscntrl(int c) { return (c >= 0 && c < 0x20) || c == 0x7f; }
int AA_SYSV bi_ispunct(int c) { return bi_isgraph(c) && !bi_isalnum(c); }
int AA_SYSV bi_isblank(int c) { return c == ' ' || c == '\t'; }
int AA_SYSV bi_isascii(int c) { return c >= 0 && c < 0x80; }
int AA_SYSV bi_toupper(int c) { return bi_islower(c) ? c - 32 : c; }
int AA_SYSV bi_tolower(int c) { return bi_isupper(c) ? c + 32 : c; }
int AA_SYSV bi_toascii(int c) { return c & 0x7f; }
// _toupper, _tolower: for a lower-case, an upper-case letter only.
int AA_SYSV bi_letter_upper(int c) { return c ^ 0x20; }
int AA_SYSV bi_letter_lower(int c) { return c | 0x20; }

// fnmatch (fnmatch.h; bionic's is OpenBSD's): shell patterns with *, ? and bracket expressions
// ([a-z], [!x] or [^x], the classes [:alpha:]... of the C locale), backslash escapes unless
// FNM_NOESCAPE, FNM_PATHNAME (wildcards and brackets never match '/'), FNM_PERIOD (a leading
// period, after a '/' with FNM_PATHNAME, only matches a period), FNM_LEADING_DIR (the rest
// after a '/' may be ignored) and FNM_CASEFOLD. 0 when the string matches, FNM_NOMATCH (1)
// otherwise.
constexpr int kFnmNoescape = 0x01, kFnmPathname = 0x02, kFnmPeriod = 0x04, kFnmLeadingDir = 0x08,
              kFnmCasefold = 0x10, kFnmNomatch = 1;

int fold(int c, int flags) {
  return (flags & kFnmCasefold) && c >= 'A' && c <= 'Z' ? c - 'A' + 'a' : c;
}

bool in_class(const char* name, size_t len, int c) {
  auto is = [&](const char* n) { return std::strlen(n) == len && std::memcmp(n, name, len) == 0; };
  if (is("alnum")) return std::isalnum(c);
  if (is("alpha")) return std::isalpha(c);
  if (is("blank")) return c == ' ' || c == '\t';
  if (is("cntrl")) return std::iscntrl(c);
  if (is("digit")) return c >= '0' && c <= '9';
  if (is("graph")) return std::isgraph(c);
  if (is("lower")) return c >= 'a' && c <= 'z';
  if (is("print")) return std::isprint(c);
  if (is("punct")) return std::ispunct(c);
  if (is("space")) return std::isspace(c);
  if (is("upper")) return c >= 'A' && c <= 'Z';
  if (is("xdigit")) return std::isxdigit(c);
  return false;
}

// A bracket expression at `p` (after '['): its end (after ']') and whether c is in it, or
// nullptr when it is not well formed (then '[' is an ordinary character).
const char* bracket(const char* p, int c, int flags, bool& matched) {
  bool negate = *p == '!' || *p == '^';
  if (negate) ++p;
  bool ok = false;
  bool first = true;
  int test = fold(c, flags);
  while (first || *p != ']') {
    first = false;
    if (*p == '\0') return nullptr;
    if (*p == '/' && (flags & kFnmPathname)) return nullptr;
    if (*p == '[' && p[1] == ':') {
      const char* end = std::strstr(p + 2, ":]");
      if (end) {
        if (in_class(p + 2, size_t(end - p - 2), c)) ok = true;
        p = end + 2;
        continue;
      }
    }
    int lo = (unsigned char)*p;
    if (lo == '\\' && !(flags & kFnmNoescape) && p[1]) lo = (unsigned char)*++p;
    ++p;
    int hi = lo;
    if (*p == '-' && p[1] != ']' && p[1] != '\0') {
      hi = (unsigned char)p[1];
      p += 2;
      if (hi == '\\' && !(flags & kFnmNoescape) && *p) hi = (unsigned char)*p++;
    }
    if (fold(lo, flags) <= test && test <= fold(hi, flags)) ok = true;
  }
  matched = ok != negate;
  return p + 1;
}

bool leading_period(const char* string, const char* s, int flags) {
  return *s == '.' && (flags & kFnmPeriod) &&
         (s == string || ((flags & kFnmPathname) && s[-1] == '/'));
}

int match(const char* pattern, const char* string, const char* s, int flags) {
  const char* p = pattern;
  for (;;) {
    char c = *p++;
    switch (c) {
      case '\0':
        if ((flags & kFnmLeadingDir) && *s == '/') return 0;
        return *s == '\0' ? 0 : kFnmNomatch;
      case '?':
        if (*s == '\0') return kFnmNomatch;
        if (*s == '/' && (flags & kFnmPathname)) return kFnmNomatch;
        if (leading_period(string, s, flags)) return kFnmNomatch;
        ++s;
        break;
      case '*': {
        while (*p == '*') ++p;
        if (leading_period(string, s, flags)) return kFnmNomatch;
        if (*p == '\0') {
          if (flags & kFnmPathname) {
            return (flags & kFnmLeadingDir) || std::strchr(s, '/') == nullptr ? 0 : kFnmNomatch;
          }
          return 0;
        }
        if (*p == '/' && (flags & kFnmPathname)) {
          s = std::strchr(s, '/');
          if (!s) return kFnmNomatch;
          break;
        }
        for (; *s; ++s) {
          if (match(p, string, s, flags & ~kFnmPeriod) == 0) return 0;
          if (*s == '/' && (flags & kFnmPathname)) break;
        }
        return match(p, string, s, flags & ~kFnmPeriod) == 0 ? 0 : kFnmNomatch;
      }
      case '[': {
        if (*s == '\0') return kFnmNomatch;
        if (*s == '/' && (flags & kFnmPathname)) return kFnmNomatch;
        if (leading_period(string, s, flags)) return kFnmNomatch;
        bool matched = false;
        const char* end = bracket(p, (unsigned char)*s, flags, matched);
        if (!end) {  // an ordinary '['
          if (*s != '[') return kFnmNomatch;
        } else {
          if (!matched) return kFnmNomatch;
          p = end;
        }
        ++s;
        break;
      }
      case '\\':
        if (!(flags & kFnmNoescape)) {
          c = *p++;
          if (c == '\0') {
            c = '\\';
            --p;
          }
        }
        [[fallthrough]];
      default:
        if (fold((unsigned char)c, flags) != fold((unsigned char)*s, flags)) {
          if ((flags & kFnmLeadingDir) && *s == '\0' && c == '/') return 0;
          return kFnmNomatch;
        }
        ++s;
        break;
    }
  }
}

int AA_SYSV bi_fnmatch(const char* pattern, const char* string, int flags) {
  if (!pattern || !string) return kFnmNomatch;
  return match(pattern, string, string, flags);
}

// basename (bionic's libgen.cpp, POSIX): the last component without trailing slashes, in a
// thread's own buffer: "/usr/lib/" gives "lib", "/" gives "/", null or "" gives ".".
char* AA_SYSV bi_basename(const char* path) {
  thread_local char buffer[4096];  // PATH_MAX
  if (!path || !*path) return std::strcpy(buffer, ".");
  size_t end = std::strlen(path);
  while (end > 1 && path[end - 1] == '/') --end;
  size_t start = end;
  while (start > 0 && path[start - 1] != '/') --start;
  if (end == 1 && path[0] == '/') start = 0;
  size_t n = end - start;
  if (n >= sizeof buffer) return set_errno(kENAMETOOLONG), nullptr;
  std::memcpy(buffer, path + start, n);
  buffer[n] = 0;
  return buffer;
}

// dirname (libgen.cpp): what precedes the last component, "." or "/" when nothing does, in a
// buffer of the thread. __gnu_basename: what follows the last slash of the argument itself.
char* AA_SYSV bi_dirname(const char* path) {
  thread_local char buffer[4096];
  size_t end = path ? std::strlen(path) : 0;
  while (end > 1 && path[end - 1] == '/') --end;
  while (end > 0 && path[end - 1] != '/') --end;  // the last component
  const bool rooted = end > 0;
  while (end > 1 && path[end - 1] == '/') --end;
  if (end >= sizeof buffer) return set_errno(kENAMETOOLONG), nullptr;
  if (rooted) {
    std::memcpy(buffer, path, end);
  } else {
    buffer[0] = '.';
    end = 1;
  }
  buffer[end] = 0;
  return buffer;
}
const char* AA_SYSV bi_gnu_basename(const char* path) {
  const char* slash = std::strrchr(path, '/');
  return slash ? slash + 1 : path;
}
const char* AA_SYSV bi_strerrorname_np(int e) { return errno_name(e); }

}  // namespace

void add_string(Table& t) {
  t["basename"] = addr(&bi_basename);
  t["dirname"] = addr(&bi_dirname);
  t["__gnu_basename"] = addr(&bi_gnu_basename);
  t["stpncpy"] = addr(&bi_stpncpy);
  t["strchrnul"] = addr(&bi_strchrnul);
  t["memccpy"] = addr(&bi_memccpy);
  t["memset_explicit"] = addr(&bi_memset_explicit);
  t["swab"] = addr(&bi_swab);
  t["ffs"] = addr(&bi_ffs);
  t["ffsl"] = addr(&bi_ffsl);
  t["ffsll"] = addr(&bi_ffsl);
  t["strerrorname_np"] = addr(&bi_strerrorname_np);
  t["fnmatch"] = addr(&bi_fnmatch);
  t["memcpy"] = WRAP(&std::memcpy);
  t["memmove"] = WRAP(&std::memmove);
  t["memset"] = WRAP(&std::memset);
  t["memcmp"] = WRAP(&std::memcmp);
  t["memchr"] = addr(&bi_memchr);
  t["memrchr"] = WRAP(&memrchr_impl);
  t["memmem"] = addr(&bi_memmem);
  t["mempcpy"] = addr(&bi_mempcpy);
  t["strlen"] = WRAP(&std::strlen);
  t["strnlen"] = WRAP(&strnlen);
  t["strcmp"] = WRAP(&std::strcmp);
  t["strncmp"] = WRAP(&std::strncmp);
  t["strcoll"] = WRAP(&std::strcmp);  // C locale
  t["strcpy"] = WRAP(&std::strcpy);
  t["strncpy"] = WRAP(&std::strncpy);
  t["stpcpy"] = addr(&bi_stpcpy);
  t["strcat"] = WRAP(&std::strcat);
  t["strncat"] = WRAP(&std::strncat);
  t["strlcpy"] = WRAP(&strlcpy_impl);
  t["strlcat"] = WRAP(&strlcat_impl);
  t["strchr"] = addr(&bi_strchr);
  t["strrchr"] = addr(&bi_strrchr);
  t["strstr"] = addr(&bi_strstr);
  t["strcasestr"] = addr(&bi_strcasestr);
  t["strtok"] = addr(&bi_strtok);
  t["strpbrk"] = addr(&bi_strpbrk);
  t["strspn"] = WRAP(&std::strspn);
  t["strcspn"] = WRAP(&std::strcspn);
  t["strdup"] = addr(&bi_strdup);
  t["strndup"] = addr(&bi_strndup);
  t["strtok_r"] = addr(&bi_strtok_r);
  t["strsep"] = addr(&bi_strsep);
  t["strcasecmp"] = addr(&bi_strcasecmp);
  t["strncasecmp"] = addr(&bi_strncasecmp);
  t["strerror"] = addr(&bi_strerror);
  t["strerror_r"] = addr(&bi_strerror_r);
  t["__gnu_strerror_r"] = addr(&bi_gnu_strerror_r);

  t["__memcpy_chk"] = addr(&bi_memcpy_chk);
  t["__memmove_chk"] = addr(&bi_memmove_chk);
  t["__memset_chk"] = addr(&bi_memset_chk);
  t["__memchr_chk"] = addr(&bi_memchr_chk);
  t["__memrchr_chk"] = addr(&bi_memrchr_chk);
  t["__strlen_chk"] = addr(&bi_strlen_chk);
  t["__strcpy_chk"] = addr(&bi_strcpy_chk);
  t["__stpcpy_chk"] = addr(&bi_stpcpy_chk);
  t["__strncpy_chk"] = addr(&bi_strncpy_chk);
  t["__strncpy_chk2"] = addr(&bi_strncpy_chk2);
  t["__mempcpy_chk"] = addr(&bi_mempcpy_chk);
  t["__stpncpy_chk"] = addr(&bi_stpncpy_chk);
  t["__stpncpy_chk2"] = addr(&bi_stpncpy_chk2);
  t["__strcat_chk"] = addr(&bi_strcat_chk);
  t["__strncat_chk"] = addr(&bi_strncat_chk);
  t["__strchr_chk"] = addr(&bi_strchr_chk);
  t["__strrchr_chk"] = addr(&bi_strrchr_chk);
  t["__strlcpy_chk"] = addr(&bi_strlcpy_chk);
  t["__strlcat_chk"] = addr(&bi_strlcat_chk);

  t["isalpha"] = addr(&bi_isalpha);
  t["isdigit"] = addr(&bi_isdigit);
  t["isalnum"] = addr(&bi_isalnum);
  t["isspace"] = addr(&bi_isspace);
  t["isupper"] = addr(&bi_isupper);
  t["islower"] = addr(&bi_islower);
  t["isxdigit"] = addr(&bi_isxdigit);
  t["isprint"] = addr(&bi_isprint);
  t["isgraph"] = addr(&bi_isgraph);
  t["iscntrl"] = addr(&bi_iscntrl);
  t["ispunct"] = addr(&bi_ispunct);
  t["isblank"] = addr(&bi_isblank);
  t["isascii"] = addr(&bi_isascii);
  t["toupper"] = addr(&bi_toupper);
  t["tolower"] = addr(&bi_tolower);
  t["_toupper"] = addr(&bi_letter_upper);
  t["_tolower"] = addr(&bi_letter_lower);
  t["toascii"] = addr(&bi_toascii);
}

}  // namespace aa::bionic
