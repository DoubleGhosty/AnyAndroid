// Library of the bionic tests (test_bionic.cpp, bionic_posix_*): what libc++_shared.so and other
// NDK libraries need of libc beyond the basics: locales, multibyte and wide characters, sscanf,
// directories and paths, read-write locks, timed waits, sysconf, strftime, dl_iterate_phdr,
// syscall and the pre-API 23 __sF array. Declarations are bionic's (android-17.0.0_r1), LP64.
// Each function returns 0, or the number of the first check that failed.
#include <stddef.h>
#include <stdint.h>

typedef struct __sFILE FILE;
extern FILE* stdout;
extern char __sF[];
extern int* __errno(void);
#define errno (*__errno())
typedef struct __locale_t* locale_t;
#define LC_GLOBAL_LOCALE ((locale_t)-1L)
#define LC_ALL 6
#define LC_ALL_MASK 0x1fbf
struct lconv { char* decimal_point; char* thousands_sep; };
typedef struct { uint8_t seq[4]; char reserved[4]; } mbstate_t;
typedef int wint_t;

extern size_t strlen(const char*);
extern int strcmp(const char*, const char*);
extern int snprintf(char*, size_t, const char*, ...);
extern locale_t newlocale(int, const char*, locale_t);
extern locale_t uselocale(locale_t);
extern void freelocale(locale_t);
extern char* setlocale(int, const char*);
extern struct lconv* localeconv(void);
extern size_t __ctype_get_mb_cur_max(void);
extern int isdigit_l(int, locale_t);
extern int toupper_l(int, locale_t);
extern size_t mbrtowc(wchar_t*, const char*, size_t, mbstate_t*);
extern size_t wcrtomb(char*, wchar_t, mbstate_t*);
extern size_t mbsrtowcs(wchar_t*, const char**, size_t, mbstate_t*);
extern size_t wcslen(const wchar_t*);
extern long wcstol(const wchar_t*, wchar_t**, int);
extern wint_t towupper(wint_t);
extern int iswalpha(wint_t);
extern int iswspace(wint_t);
extern int sscanf(const char*, const char*, ...);
extern int swprintf(wchar_t*, size_t, const wchar_t*, ...);

struct dirent { uint64_t d_ino; int64_t d_off; unsigned short d_reclen; unsigned char d_type; char d_name[256]; };
typedef struct DIR DIR;
extern DIR* opendir(const char*);
extern struct dirent* readdir(DIR*);
extern int closedir(DIR*);
extern int mkdir(const char*, unsigned);
extern int open(const char*, int, ...);
extern long write(int, const void*, size_t);
extern int close(int);
extern char* realpath(const char*, char*);
extern int truncate(const char*, long);
struct stat { uint64_t st_dev, st_ino, st_nlink; unsigned st_mode, st_uid, st_gid, pad; uint64_t st_rdev; long st_size, st_blksize, st_blocks; long t[6]; long pad3[3]; };
extern int stat(const char*, struct stat*);
struct statvfs { unsigned long f_bsize, f_frsize, f_blocks, f_bfree, f_bavail, f_files, f_ffree, f_favail, f_fsid, f_flag, f_namemax; uint32_t r[6]; };
extern int statvfs(const char*, struct statvfs*);
extern long pathconf(const char*, int);

typedef struct { int32_t state[14]; } pthread_rwlock_t;
typedef struct { int32_t state[12]; } pthread_cond_t;
typedef struct { int32_t state[10]; } pthread_mutex_t;
struct timespec { long tv_sec, tv_nsec; };
extern int pthread_rwlock_rdlock(pthread_rwlock_t*);
extern int pthread_rwlock_wrlock(pthread_rwlock_t*);
extern int pthread_rwlock_tryrdlock(pthread_rwlock_t*);
extern int pthread_rwlock_trywrlock(pthread_rwlock_t*);
extern int pthread_rwlock_unlock(pthread_rwlock_t*);
extern int pthread_mutex_lock(pthread_mutex_t*);
extern int pthread_mutex_unlock(pthread_mutex_t*);
extern int pthread_cond_timedwait(pthread_cond_t*, pthread_mutex_t*, const struct timespec*);
extern int pthread_join(long, void**);
extern long pthread_self(void);

extern long sysconf(int);
struct tm { int tm_sec, tm_min, tm_hour, tm_mday, tm_mon, tm_year, tm_wday, tm_yday, tm_isdst; long tm_gmtoff; const char* tm_zone; };
extern size_t strftime(char*, size_t, const char*, const struct tm*);
struct dl_phdr_info { uint64_t addr; const char* name; const void* phdr; uint16_t phnum; };
extern int dl_iterate_phdr(int (*)(struct dl_phdr_info*, size_t, void*), void*);
extern long syscall(long, ...);
extern int gettid(void);

int locales(void) {
  if (uselocale(0) != LC_GLOBAL_LOCALE) return 1;
  if (__ctype_get_mb_cur_max() != 4) return 2;
  locale_t c = newlocale(LC_ALL_MASK, "C", 0);
  if (!c) return 3;
  uselocale(c);
  if (__ctype_get_mb_cur_max() != 1) return 4;
  if (!isdigit_l('7', c) || toupper_l('q', c) != 'Q') return 5;
  uselocale(LC_GLOBAL_LOCALE);
  freelocale(c);
  errno = 0;
  if (newlocale(LC_ALL_MASK, "fr_FR.UTF-8", 0) || errno != 2) return 6;  // ENOENT
  if (strcmp(setlocale(LC_ALL, "C"), "C") != 0 || __ctype_get_mb_cur_max() != 1) return 7;
  if (strcmp(setlocale(LC_ALL, ""), "C.UTF-8") != 0 || __ctype_get_mb_cur_max() != 4) return 8;
  if (strcmp(localeconv()->decimal_point, ".") != 0) return 9;
  return 0;
}

int wide(void) {
  mbstate_t st = {{0}};
  wchar_t wc = 0;
  if (mbrtowc(&wc, "\xc3\xa9", 2, &st) != 2 || wc != 0xe9) return 1;
  if (mbrtowc(&wc, "\xe2\x82", 2, &st) != (size_t)-2) return 2;  // incomplete: kept in the state
  if (mbrtowc(&wc, "\xac", 1, &st) != 1 || wc != 0x20ac) return 3;
  if (mbrtowc(&wc, "\xff", 1, &st) != (size_t)-1 || errno != 84) return 4;  // EILSEQ
  char buf[8];
  if (wcrtomb(buf, 0x1f600, 0) != 4 || (unsigned char)buf[0] != 0xf0 || (unsigned char)buf[3] != 0x80) return 5;
  const char* src = "a\xc3\xa9\xe2\x82\xac";
  wchar_t out[8];
  if (mbsrtowcs(out, &src, 8, 0) != 3 || src || out[2] != 0x20ac || wcslen(out) != 3) return 6;
  wchar_t* end;
  if (wcstol(L"  -42x", &end, 10) != -42 || *end != L'x') return 7;
  if (towupper(0xe9) != 0xc9 || !iswalpha(0x3b1) || iswalpha(L'1') || !iswspace(0x2003)) return 8;
  wchar_t w[16];
  if (swprintf(w, 16, L"%d-%s", 42, "ok") != 5 || w[2] != L'-' || w[4] != L'k') return 9;
  if (swprintf(w, 3, L"%d", 12345) != -1) return 10;
  return 0;
}

int scanning(void) {
  int i = 0, n = 0, h = 0;
  char word[8], set[8];
  double d = 0;
  if (sscanf("12 abcdef 3.5 0x1f [xy]", "%d %3s%*s %lf %i [%[^]]]%n", &i, word, &d, &h, set, &n) != 5) return 1;
  if (i != 12 || strcmp(word, "abc") != 0 || d != 3.5 || h != 31 || strcmp(set, "xy") != 0 || n != 23) return 2;
  if (sscanf("", "%d", &i) != -1) return 3;
  if (sscanf("abc", "%d", &i) != 0) return 4;
  char c[3] = {0};
  if (sscanf("  xyz", "%2c", c) != 1 || c[0] != ' ' || c[1] != ' ') return 5;
  return 0;
}

int directories(const char* base) {
  char dir[256], file[256], path[512], resolved[512];
  snprintf(dir, sizeof dir, "%s/dir", base);
  snprintf(file, sizeof file, "%s/dir/f", base);
  if (mkdir(dir, 0700) != 0) return 1;
  int fd = open(file, 0101 /* O_WRONLY|O_CREAT */, 0600);
  if (fd < 0 || write(fd, "abcdef", 6) != 6 || close(fd) != 0) return 2;
  DIR* d = opendir(dir);
  if (!d) return 3;
  int dot = 0, dotdot = 0, f = 0;
  struct dirent* e;
  while ((e = readdir(d))) {
    if (!strcmp(e->d_name, ".")) dot = e->d_type == 4;
    else if (!strcmp(e->d_name, "..")) dotdot = 1;
    else if (!strcmp(e->d_name, "f")) f = e->d_type == 8;
  }
  if (closedir(d) != 0 || !dot || !dotdot || !f) return 4;
  errno = 0;
  if (opendir(file) || errno != 20) return 5;  // ENOTDIR
  snprintf(path, sizeof path, "%s/dir/../dir/./f", base);
  if (!realpath(path, resolved) || strcmp(resolved, file) != 0) return 6;
  if (truncate(file, 2) != 0) return 7;
  struct stat st;
  if (stat(file, &st) != 0 || st.st_size != 2) return 8;
  struct statvfs vfs;
  if (statvfs(dir, &vfs) != 0 || vfs.f_bsize != 4096 || vfs.f_namemax != 255) return 9;
  if (pathconf(dir, 4 /* _PC_NAME_MAX */) != 255) return 10;
  return 0;
}

int locks(void) {
  pthread_rwlock_t rw = {{0}};
  if (pthread_rwlock_rdlock(&rw) || pthread_rwlock_rdlock(&rw)) return 1;
  if (pthread_rwlock_trywrlock(&rw) != 16) return 2;  // EBUSY
  if (pthread_rwlock_unlock(&rw) || pthread_rwlock_unlock(&rw)) return 3;
  if (pthread_rwlock_wrlock(&rw)) return 4;
  if (pthread_rwlock_tryrdlock(&rw) != 16) return 5;
  if (pthread_rwlock_unlock(&rw)) return 6;
  pthread_mutex_t m = {{0}};
  pthread_cond_t c = {{0}};
  struct timespec past = {1, 0};
  if (pthread_mutex_lock(&m) || pthread_cond_timedwait(&c, &m, &past) != 110 || pthread_mutex_unlock(&m)) return 7;
  if (pthread_join(pthread_self(), 0) != 35) return 8;  // EDEADLK
  return 0;
}

static int count_self(struct dl_phdr_info* info, size_t size, void* data) {
  if (size >= sizeof(struct dl_phdr_info) && info->phnum > 0 && info->name && strlen(info->name) > 0) ++*(int*)data;
  return 0;
}

int misc(void) {
  if (sysconf(0x27) != 4096 || sysconf(0x61) < 1) return 1;
  errno = 0;
  if (sysconf(9999) != -1 || errno != 22) return 2;
  struct tm t = {0, 30, 10, 4, 2, 126, 3, 62, 0, 0, "UTC"};
  char buf[64];
  if (strftime(buf, sizeof buf, "%Y-%m-%d %H:%M:%S %a %b %j %u %Z", &t) != 37 ||
      strcmp(buf, "2026-03-04 10:30:00 Wed Mar 063 3 UTC") != 0)
    return 3;
  if (strftime(buf, 4, "%Y-%m", &t) != 0) return 4;
  int libraries = 0;
  if (dl_iterate_phdr(count_self, &libraries) != 0 || libraries < 1) return 5;
  if (syscall(186 /* gettid */) != gettid()) return 6;
  if ((char*)stdout != __sF + 152) return 7;
  return 0;
}
