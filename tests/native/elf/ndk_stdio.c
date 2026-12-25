// stdio.h, stdio_ext.h, err.h and what wchar.h adds to them (test_bionic.cpp, test_arm64.cpp),
// called as a library of the NDK calls them, on x86_64 and on arm64. Declarations and expected
// results are bionic's (android-17.0.0_r1). Each function takes a directory it may write in and
// returns 0, or the line of the first check that failed.
#pragma clang diagnostic ignored "-Wformat"
#pragma clang diagnostic ignored "-Wformat-extra-args"
#pragma clang diagnostic ignored "-Wformat-invalid-specifier"
#include <stdarg.h>
#include <stddef.h>
#include <stdint.h>

typedef long ssize_t;

#define CHECK(c) do { if (!(c)) return __LINE__; } while (0)
enum { ENOENT = 2, EBADF = 9, EBUSY = 16, EINVAL = 22, ENOSPC = 28, ESPIPE = 29, ENOSYS = 38, EOVERFLOW = 75, EILSEQ = 84 };
#define EOF (-1)
#define WEOF 0xffffffffu
enum { SEEK_SET, SEEK_CUR, SEEK_END };
enum { _IOFBF, _IOLBF, _IONBF };

typedef struct __sFILE FILE;
extern FILE *stdin, *stdout, *stderr;
extern int* __errno(void);
#define errno (*__errno())
extern size_t strlen(const char*);
extern int strcmp(const char*, const char*), strncmp(const char*, const char*, size_t), memcmp(const void*, const void*, size_t);
extern void *memset(void*, int, size_t), *malloc(size_t), free(void*);
extern int wcscmp(const wchar_t*, const wchar_t*);
extern int open(const char*, int, ...), close(int), unlink(const char*), access(const char*, int);
extern ssize_t read(int, void*, size_t), write(int, const void*, size_t);

extern int snprintf(char*, size_t, const char*, ...), sprintf(char*, const char*, ...), asprintf(char**, const char*, ...);
extern int vsnprintf(char*, size_t, const char*, va_list);
extern int swprintf(wchar_t*, size_t, const wchar_t*, ...), vswprintf(wchar_t*, size_t, const wchar_t*, va_list);
extern int fprintf(FILE*, const char*, ...), fwprintf(FILE*, const wchar_t*, ...), dprintf(int, const char*, ...);
extern int vfwprintf(FILE*, const wchar_t*, va_list);
extern int sscanf(const char*, const char*, ...), swscanf(const wchar_t*, const wchar_t*, ...);
extern int fscanf(FILE*, const char*, ...), fwscanf(FILE*, const wchar_t*, ...);

extern FILE *fopen(const char*, const char*), *fdopen(int, const char*), *freopen(const char*, const char*, FILE*);
extern FILE *popen(const char*, const char*), *tmpfile(void);
extern int fclose(FILE*), fflush(FILE*), fpurge(FILE*), fileno(FILE*);
extern size_t fread(void*, size_t, size_t, FILE*), fwrite(const void*, size_t, size_t, FILE*);
extern int fgetc(FILE*), ungetc(int, FILE*), fputc(int, FILE*), fputs(const char*, FILE*);
extern int getc_unlocked(FILE*), putc_unlocked(int, FILE*), feof_unlocked(FILE*);
extern char *fgets(char*, int, FILE*), *fgetln(FILE*, size_t*);
extern ssize_t getline(char**, size_t*, FILE*), getdelim(char**, size_t*, int, FILE*);
extern int feof(FILE*), ferror(FILE*);
extern void clearerr(FILE*), rewind(FILE*);
extern int fseek(FILE*, long, int), fgetpos(FILE*, int64_t*), fsetpos(FILE*, const int64_t*);
extern long ftell(FILE*);
extern int setvbuf(FILE*, char*, int, size_t);
extern void flockfile(FILE*), funlockfile(FILE*);
extern int ftrylockfile(FILE*);
extern size_t __fbufsize(FILE*), __fpending(FILE*), __freadahead(FILE*);
extern int __freading(FILE*), __fwriting(FILE*), __freadable(FILE*), __fwritable(FILE*), __flbf(FILE*);
extern int __fsetlocking(FILE*, int);
extern void __fseterr(FILE*), _flushlbf(void);
extern FILE* funopen(const void*, int (*)(void*, char*, int), int (*)(void*, const char*, int),
                     int64_t (*)(void*, int64_t, int), int (*)(void*));
extern FILE *fmemopen(void*, size_t, const char*), *open_memstream(char**, size_t*), *open_wmemstream(wchar_t**, size_t*);
extern char *mktemp(char*), *tempnam(const char*, const char*), *tmpnam(char*), *ctermid(char*);
extern int mkstemps(char*, int), mkostemps(char*, int, int);
extern int setenv(const char*, const char*, int);

extern uint32_t fgetwc(FILE*), ungetwc(uint32_t, FILE*), fputwc(wchar_t, FILE*);
extern wchar_t* fgetws(wchar_t*, int, FILE*);
extern int fputws(const wchar_t*, FILE*), fwide(FILE*, int);

static char g_text[512];
static wchar_t g_wide[256];
#define SAY(expected, ...) (snprintf(g_text, sizeof g_text, __VA_ARGS__) == (int)sizeof(expected) - 1 && !strcmp(g_text, expected))
#define SAY_WIDE(expected, ...) \
  (swprintf(g_wide, 256, __VA_ARGS__) == (int)(sizeof(expected) / sizeof(wchar_t)) - 1 && !wcscmp(g_wide, expected))

// --- printf ---------------------------------------------------------------------------------------

int print_numbers(const char* dir) {
  (void)dir;
  CHECK(SAY("-7|  42|42  |0042|+42| 42", "%d|%4d|%-4d|%04d|%+d|% d", -7, 42, 42, 42, 42, 42));
  CHECK(SAY("00042|   042|042   ||0", "%.5d|%6.3d|%-6.3d|%.0d|%d", 42, 42, 42, 0, 0));
  CHECK(SAY("-128|255|-1|65535|4294967295", "%hhd|%hhu|%hd|%hu|%u", 128, 255, 65535, 65535, -1));
  CHECK(SAY("9223372036854775807|18446744073709551615|-1|12", "%ld|%llu|%jd|%zu", INT64_MAX, UINT64_MAX, (intmax_t)-1, (size_t)12));
  CHECK(SAY("ff|0XFF|0xff|377|0377|0|0", "%x|%#X|%#x|%o|%#o|%#o|%#x", 255, 255, 255, 255, 255, 0, 0));
  CHECK(SAY("101|0b101|0B101|00000101", "%b|%#b|%#B|%08b", 5, 5, 5, 5));
  CHECK(SAY("-1|255|-1|4294967295|-1", "%w8d|%w8u|%w16d|%w32u|%wf32d", 255, 255, 65535, -1, (int64_t)-1));
  CHECK(SAY("0x0|0x1f| 0x1f", "%p|%p|%5p", NULL, (void*)31, (void*)31));
  CHECK(SAY("  +07|x  |%|k", "%+5.2d|%-3c|%%|%k", 7, 'x'));
  CHECK(SAY("7 9 7", "%2$d %1$d %2$d", 9, 7));
  CHECK(SAY("   3.14|0009", "%2$*1$.*3$f|%4$04d", 7, 3.14159, 2, 9));
  return 0;
}
int print_floats(const char* dir) {
  (void)dir;
  CHECK(SAY("1.500000|2|-0.0|1e+10|1.5E-07", "%f|%.0f|%.1f|%.0e|%.1E", 1.5, 2.5, -0.0, 1e10, 1.5e-7));
  CHECK(SAY("0.0001|1e-05|100000|1e+06|1.00000", "%g|%g|%g|%g|%#g", 1e-4, 1e-5, 1e5, 1e6, 1.0));
  CHECK(SAY("inf|-INF|nan|  inf|+inf", "%f|%F|%f|%05f|%+f", __builtin_inf(), -__builtin_inf(), __builtin_nan(""), __builtin_inf(), __builtin_inf()));
  CHECK(SAY("0x1.8p+0|0X1P-1|0x0p+0|0x1.00p+0|0x1.p+0", "%a|%A|%a|%.2a|%#a", 1.5, 0.5, 0.0, 1.0, 1.0));
  CHECK(SAY("0x1.999999999999ap-4|0x1.ap-4|0x0000001p+0", "%a|%.1a|%012a", 0.1, 0.1, 1.0));
  CHECK(SAY("0x1p-1074|0x1.fffffffffffffp+1023", "%a|%a", 0x1p-1074, 0x1.fffffffffffffp+1023));
  CHECK(SAY("0.1000000000000000000000000000000000048|0x1.8p+0|1.5", "%.37Lf|%La|%Lg", 0.1L, 1.5L, 1.5L));
  CHECK(SAY("1 2.5 3 4.5 5 6.5 7 8.5 9 10.5 11 12.5", "%d %g %d %g %d %g %d %g %d %g %d %Lg", 1, 2.5, 3, 4.5, 5, 6.5, 7, 8.5, 9, 10.5, 11, 12.5L));
  CHECK(snprintf(g_text, 4, "%.400f", 1.0) == 402 && !strcmp(g_text, "1.0"));
  return 0;
}
int print_text(const char* dir) {
  (void)dir;
  CHECK(SAY("abc|  ab|ab  |(null)|(nu", "%s|%4.2s|%-4.2s|%s|%.3s", "abc", "abc", "abc", (char*)NULL, (char*)NULL));
  CHECK(SAY("h\xc3\xa9|h|\xc3\xa9|\xf0\x9f\x98\x80", "%ls|%.2ls|%lc|%C", L"h\u00e9", L"h\u00e9", 0xe9, 0x1f600));
  CHECK(SAY("h\xc3\xa9|", "%S|", L"h\u00e9"));
  errno = 0;
  CHECK(snprintf(g_text, 16, "ab%lsc", L"\x7fffffff") == -1 && errno == EILSEQ && !strcmp(g_text, "ab"));
  errno = ENOENT;
  CHECK(SAY("No such file or directory|ENOENT|No", "%m|%#m|%.2m"));
  errno = 9999;
  CHECK(SAY("Unknown error 9999|9999", "%m|%#m"));
  CHECK(snprintf(NULL, 0, "%d", 12345) == 5 && snprintf(g_text, 3, "%d", 12345) == 5 && !strcmp(g_text, "12"));
  CHECK(sprintf(g_text, "%s-%c", "a", 'b') == 3 && !strcmp(g_text, "a-b"));
  char* text;
  CHECK(asprintf(&text, "%0*d", 300, 7) == 300 && strlen(text) == 300 && text[299] == '7' && text[0] == '0');
  free(text);
  return 0;
}
static int format_wide(wchar_t* s, size_t n, const wchar_t* format, ...) {
  va_list ap;
  va_start(ap, format);
  const int r = vswprintf(s, n, format, ap);
  va_end(ap);
  return r;
}
int print_wide(const char* dir) {
  (void)dir;
  CHECK(SAY_WIDE(L"h\u00e9|  un|x|\u00e9|7", L"%ls|%4s|%c|%lc|%d", L"h\u00e9", "un", 'x', 0xe9, 7));
  CHECK(SAY_WIDE(L"\u00e9t\u00e9|\u00e9t|(null)|(null)", L"%s|%.2s|%s|%ls", "\xc3\xa9t\xc3\xa9", "\xc3\xa9t\xc3\xa9", (char*)NULL, (wchar_t*)NULL));
  CHECK(SAY_WIDE(L"1.50|0x1.8p+0|2 1|0x1f|%", L"%.2f|%a|%4$d %3$d|%5$p|%%", 1.5, 1.5, 1, 2, (void*)31));
  CHECK(SAY_WIDE(L"1 2.5 3 4.5 5 6.5 7 8.5", L"%d %g %d %g %d %g %d %Lg", 1, 2.5, 3, 4.5, 5, 6.5, 7, 8.5L));
  errno = 0;
  CHECK(swprintf(g_wide, 4, L"%d", 12345) == -1 && errno == EOVERFLOW && !wcscmp(g_wide, L"123"));
  CHECK(swprintf(g_wide, 6, L"%d", 12345) == 5 && !wcscmp(g_wide, L"12345"));
  errno = 0;
  CHECK(swprintf(g_wide, 0, L"x") == -1 && errno == EINVAL);
  errno = 0;
  CHECK(swprintf(g_wide, 9, L"%s", "\xff") == -1 && errno == EILSEQ);
  CHECK(format_wide(g_wide, 64, L"%d %s %.1f", 1, "deux", 3.0) == 10 && !wcscmp(g_wide, L"1 deux 3.0"));
  return 0;
}

// --- Streams --------------------------------------------------------------------------------------

static char g_path[256];
static const char* in(const char* dir, const char* name) {
  snprintf(g_path, sizeof g_path, "%s/%s", dir, name);
  return g_path;
}
static int holds(const char* path, const char* expected) {
  char b[256];
  const int fd = open(path, 0);
  const ssize_t n = read(fd, b, sizeof b);
  close(fd);
  return n == (ssize_t)strlen(expected) && !memcmp(b, expected, (size_t)n);
}

int stream_files(const char* dir) {
  char b[32], path[256];
  sprintf(path, "%s/flux.txt", dir);
  unlink(path);
  errno = 0;
  CHECK(!fopen(path, "r") && errno == ENOENT);
  errno = 0;
  CHECK(!fopen(path, "q") && errno == EINVAL && !fopen(path, "") );
  FILE* f = fopen(path, "wx");
  CHECK(f && fileno(f) > 2 && __fwritable(f) && !__freadable(f) && __fwriting(f) && !__freading(f));
  CHECK(!fopen(path, "wx") && access(path, 0) == 0);
  CHECK(fputs("un\ndeux\n", f) == 0 && __fpending(f) == 8 && __fbufsize(f) == 4096 && !__flbf(f) && holds(path, ""));
  CHECK(ftell(f) == 8 && holds(path, "un\ndeux\n") && __fpending(f) == 0);
  errno = 0;
  CHECK(fgetc(f) == EOF && errno == EBADF && ferror(f) && !feof(f));
  clearerr(f);
  CHECK(!ferror(f) && fclose(f) == 0);

  CHECK((f = fopen(path, "r+")) && fgetc(f) == 'u' && __freading(f) && __freadahead(f) == 7 && ftell(f) == 1);
  CHECK(ungetc('U', f) == 'U' && ftell(f) == 0 && ungetc('0', f) == '0' && __freadahead(f) == 9);
  CHECK(fgetc(f) == '0' && fgetc(f) == 'U' && fgetc(f) == 'n');
  CHECK(ungetc('n', f) == 'n' && ftell(f) == 1 && fseek(f, 1, SEEK_CUR) == 0 && fgetc(f) == '\n');
  CHECK(fgets(b, 4, f) == b && !strcmp(b, "deu") && fgets(b, sizeof b, f) && !strcmp(b, "x\n"));
  CHECK(!fgets(b, sizeof b, f) && feof(f) && !ferror(f) && feof_unlocked(f));
  CHECK(fseek(f, -5, SEEK_END) == 0 && !feof(f) && fputs("DEUX", f) == 0 && fflush(f) == 0);
  CHECK(fseek(f, 3, SEEK_SET) == 0 && fread(b, 1, 5, f) == 5 && !memcmp(b, "DEUX\n", 5));
  errno = 0;
  CHECK(fseek(f, 0, 7) == -1 && errno == EINVAL);
  errno = 0;
  CHECK(fseek(f, -100, SEEK_SET) == -1 && errno == EINVAL);
  int64_t at;
  rewind(f);
  CHECK(fgetc(f) == 'u' && fgetpos(f, &at) == 0 && at == 1 && fgetc(f) == 'n' && fsetpos(f, &at) == 0 && fgetc(f) == 'n');
  CHECK(fread(b, 3, 4, f) == 2 && feof(f) && fclose(f) == 0);

  CHECK((f = fopen(path, "a+")) && ftell(f) == 8 && fprintf(f, "%s", "trois") == 5);
  CHECK(fseek(f, 0, SEEK_SET) == 0 && fgetc(f) == 'u' && fseek(f, 0, SEEK_CUR) == 0 && fputc('!', f) == '!');
  CHECK(fclose(f) == 0 && holds(path, "un\nDEUX\ntrois!"));

  // freopen: another file under the same descriptor number, then the same file in another mode.
  CHECK((f = fopen(path, "r")) != NULL);
  const int fd = fileno(f);
  char second[256];
  sprintf(second, "%s/flux2.txt", dir);
  CHECK(freopen(second, "w", f) == f && fileno(f) == fd && fputs("ici", f) == 0);
  CHECK(freopen(NULL, "r", f) == f && fileno(f) == fd && fgets(b, sizeof b, f) && !strcmp(b, "ici"));
  CHECK(fclose(f) == 0);

  int d = open(path, 0);
  errno = 0;
  CHECK(!fdopen(d, "w") && errno == EINVAL);
  CHECK((f = fdopen(d, "r")) && fgetc(f) == 'u' && fclose(f) == 0);
  errno = 0;
  CHECK(!fdopen(d, "r") && errno == EBADF);
  errno = 0;
  CHECK(!popen("true", "r") && errno == ENOSYS);
  CHECK((d = open(path, 02001)) >= 0 && dprintf(d, "%d", 4) == 1 && close(d) == 0 && holds(path, "un\nDEUX\ntrois!4"));
  unlink(path);
  unlink(second);
  return 0;
}

int stream_buffers(const char* dir) {
  char b[64], own[8];
  const char* path = in(dir, "tampon.txt");
  FILE* f = fopen(path, "w+");
  CHECK(setvbuf(f, own, _IOFBF, sizeof own) == 0 && __fbufsize(f) == 8);
  CHECK(fputs("abcde", f) == 0 && holds(path, "") && fputs("fghij", f) == 0 && holds(path, "abcdefgh") && __fpending(f) == 2);
  CHECK(fwrite("0123456789ABCDEFGH", 1, 18, f) == 18 && fflush(f) == 0 && holds(path, "abcdefghij0123456789ABCDEFGH"));
  rewind(f);
  CHECK(fread(b, 1, 28, f) == 28 && !memcmp(b, "abcdefghij0123456789ABCDEFGH", 28) && fclose(f) == 0);
  f = fopen(path, "w");
  CHECK(setvbuf(f, NULL, _IOLBF, 0) == 0 && __flbf(f) && __fbufsize(f) == 4096);
  CHECK(fputs("un\nde", f) == 0 && holds(path, "un\n") && fputc('\n', f) == '\n' && holds(path, "un\nde\n"));
  CHECK(fputs("ux", f) == 0 && fpurge(f) == 0 && fclose(f) == 0 && holds(path, "un\nde\n"));
  f = fopen(path, "w");
  CHECK(setvbuf(f, NULL, _IONBF, 0) == 0 && __fbufsize(f) == 1 && fputc('a', f) == 'a' && holds(path, "a"));
  CHECK(fprintf(f, "%s%d", "b", 3) == 2 && holds(path, "ab3") && setvbuf(f, NULL, 9, 8) == -1);
  CHECK(putc_unlocked('c', f) == 'c' && fclose(f) == 0);
  f = fopen(path, "r");
  CHECK(getc_unlocked(f) == 'a' && fgetc(f) == 'b' && fputc('x', f) == EOF && errno == EBADF && ferror(f));
  clearerr(f);
  size_t huge = (size_t)-1;
  errno = 0;
  CHECK(fread(b, huge, 2, f) == 0 && errno == EOVERFLOW && ferror(f));
  clearerr(f);
  __fseterr(f);
  CHECK(ferror(f) && fread(b, 0, 5, f) == 0);
  flockfile(f);
  CHECK(ftrylockfile(f) == 0);
  funlockfile(f);
  funlockfile(f);
  CHECK(__fsetlocking(f, 0) == 1 && __fsetlocking(f, 2) == 1 && __fsetlocking(f, 1) == 2 && fclose(f) == 0);
  char second[256];
  sprintf(second, "%s/tampon2.txt", dir);
  f = fopen(path, "w");
  FILE* g = fopen(second, "w");
  CHECK(fputs("x", f) == 0 && fputs("y", g) == 0 && fflush(NULL) == 0 && holds(path, "x") && holds(second, "y"));
  CHECK(fputs("z", g) == 0 && holds(second, "y"));
  _flushlbf();
  CHECK(holds(second, "yz") && fclose(f) == 0 && fclose(g) == 0 && unlink(path) == 0 && unlink(second) == 0);
  return 0;
}

int stream_lines(const char* dir) {
  const char* path = in(dir, "lignes.txt");
  FILE* f = fopen(path, "w+");
  char* line = NULL;
  size_t size = 0, n;
  for (int i = 0; i < 300; ++i) fputc(i == 150 ? ';' : 'a' + i % 26, f);
  fputs("\n\nfin", f);
  rewind(f);
  CHECK(getdelim(&line, &size, ';', f) == 151 && size >= 152 && line[150] == ';' && !line[151]);
  CHECK(getline(&line, &size, f) == 150 && line[149] == '\n' && getline(&line, &size, f) == 1 && !strcmp(line, "\n"));
  CHECK(getline(&line, &size, f) == 3 && !strcmp(line, "fin") && getline(&line, &size, f) == -1 && feof(f) && !ferror(f));
  errno = 0;
  CHECK(getline(NULL, &size, f) == -1 && errno == EINVAL && ferror(f));
  rewind(f);
  char* text = fgetln(f, &n);
  CHECK(text && n == 301 && text[300] == '\n' && (text = fgetln(f, &n)) && n == 1 && (text = fgetln(f, &n)) && n == 3);
  CHECK(!memcmp(text, "fin", 3) && !fgetln(f, &n));
  free(line);
  CHECK(fclose(f) == 0 && unlink(g_path) == 0);
  return 0;
}

// --- Streams that are no file's -------------------------------------------------------------------

struct Cookie {
  char text[64];
  int size, at, closed;
};
static int cookie_read(void* p, char* b, int n) {
  struct Cookie* c = p;
  int k = 0;
  for (; k < n && k < 3 && c->at < c->size; ++k) b[k] = c->text[c->at++];
  return k;
}
static int cookie_write(void* p, const char* b, int n) {
  struct Cookie* c = p;
  for (int i = 0; i < n; ++i) c->text[c->at++] = b[i];
  if (c->at > c->size) c->size = c->at;
  return n;
}
static int64_t cookie_seek(void* p, int64_t offset, int whence) {
  struct Cookie* c = p;
  c->at = (int)offset + (whence == SEEK_CUR ? c->at : whence == SEEK_END ? c->size : 0);
  return c->at;
}
static int cookie_close(void* p) {
  ((struct Cookie*)p)->closed++;
  return 0;
}
int stream_functions(const char* dir) {
  (void)dir;
  struct Cookie c = {"", 0, 0, 0};
  char b[32];
  errno = 0;
  CHECK(!funopen(&c, NULL, NULL, NULL, NULL) && errno == EINVAL);
  FILE* f = funopen(&c, cookie_read, cookie_write, cookie_seek, cookie_close);
  CHECK(f && fprintf(f, "%d-%s", 12, "bonjour") == 10 && c.size == 0 && __fbufsize(f) == 1024 && fflush(f) == 0 && c.size == 10);
  errno = 0;
  CHECK(fileno(f) == -1 && errno == EBADF);
  CHECK(fseek(f, 3, SEEK_SET) == 0 && fread(b, 1, 20, f) == 7 && !memcmp(b, "bonjour", 7) && feof(f));
  CHECK(fclose(f) == 0 && c.closed == 1);
  f = funopen(&c, cookie_read, NULL, NULL, NULL);
  errno = 0;
  CHECK(fseek(f, 0, SEEK_SET) == -1 && errno == ESPIPE && ftell(f) == -1 && fputc('a', f) == EOF && fclose(f) == 0);
  return 0;
}
int stream_memory(const char* dir) {
  (void)dir;
  char b[8] = "zzzzzzz", r[16];
  FILE* f = fmemopen(b, sizeof b, "w");
  CHECK(f && !b[0] && fputs("abc", f) == 0 && fflush(f) == 0 && !strcmp(b, "abc") && ftell(f) == 3);
  CHECK(fputs("defgh", f) == 0);
  errno = 0;
  CHECK(fflush(f) == EOF && errno == ENOSPC && !memcmp(b, "abcdefg", 8));
  errno = 0;
  CHECK(fseek(f, 9, SEEK_SET) == -1 && errno == EINVAL && fclose(f) == 0);
  CHECK((f = fmemopen("un deux", 7, "r")) && fread(r, 1, 16, f) == 7 && feof(f) && fseek(f, -4, SEEK_END) == 0);
  CHECK(fgetc(f) == 'd' && fclose(f) == 0);
  b[2] = 0;
  CHECK((f = fmemopen(b, sizeof b, "a+")) && ftell(f) == 2 && fputs("XY", f) == 0 && fclose(f) == 0 && !strcmp(b, "abXY"));
  CHECK((f = fmemopen(NULL, 32, "w+")) && fputs("prive", f) == 0 && fseek(f, 0, SEEK_SET) == 0);
  CHECK(fgets(r, sizeof r, f) && !strcmp(r, "prive") && fclose(f) == 0);

  char* text = NULL;
  size_t size = 9;
  errno = 0;
  CHECK(!open_memstream(NULL, &size) && errno == EINVAL && (f = open_memstream(&text, &size)) && text && !size);
  CHECK(fprintf(f, "%s", "bonjour") == 7 && size == 0 && fflush(f) == 0 && size == 7 && !strcmp(text, "bonjour"));
  CHECK(fseek(f, 3, SEEK_SET) == 0 && size == 3 && fputc('J', f) == 'J' && fflush(f) == 0 && size == 4 && !strcmp(text, "bonJour"));
  CHECK(fseek(f, 0, SEEK_END) == 0 && size == 7);
  for (int i = 0; i < 5000; ++i) fputc('.', f);
  CHECK(fgetc(f) == EOF && fclose(f) == 0 && size == 5007 && strlen(text) == 5007 && text[5006] == '.');
  free(text);

  wchar_t* wide = NULL;
  CHECK((f = open_wmemstream(&wide, &size)) && fwide(f, 0) == 1 && fputws(L"\u00e9t\u00e9", f) == 0 && fflush(f) == 0);
  CHECK(size == 3 && !wcscmp(wide, L"\u00e9t\u00e9") && fwprintf(f, L"-%d", 7) == 2 && fclose(f) == 0);
  CHECK(size == 5 && !wcscmp(wide, L"\u00e9t\u00e9-7"));
  free(wide);
  return 0;
}

int temporary_files(const char* dir) {
  char path[256], b[8];
  setenv("TMPDIR", dir, 1);
  FILE* f = tmpfile();
  CHECK(f && fputs("temp", f) == 0 && fseek(f, 0, SEEK_SET) == 0 && fread(b, 1, 8, f) == 4 && fclose(f) == 0);
  sprintf(path, "%s/aXXXXXXXX.txt", dir);
  const int fd = mkstemps(path, 4);
  CHECK(fd >= 0 && write(fd, "x", 1) == 1 && close(fd) == 0 && access(path, 0) == 0);
  CHECK(!strcmp(path + strlen(path) - 4, ".txt") && path[strlen(dir) + 1] == 'a' && unlink(path) == 0);
  errno = 0;
  CHECK(mkstemps(path, 4) == -1 && errno == EINVAL);
  sprintf(path, "%s/XXXXXX.t", dir);
  errno = 0;
  CHECK(mkostemps(path, 2, 01000) == -1 && errno == EINVAL && mkostemps(path, 3, 0) == -1);
  sprintf(path, "%s/bXXXXXX", dir);
  CHECK(mktemp(path) == path && access(path, 0) == -1 && path[strlen(path) - 1] != 0 && strncmp(path + strlen(dir), "/bXXXXXX", 8));
  char* name = tempnam("/nulle/part", "pre.");
  CHECK(name && !strncmp(name, dir, strlen(dir)) && !strncmp(name + strlen(dir), "/pre.", 5) && access(name, 0) == -1);
  free(name);
  CHECK((name = tmpnam(NULL)) && !strncmp(name + strlen(dir), "/tmpnam.", 8) && !strcmp(ctermid(NULL), "/dev/tty"));
  return 0;
}

// --- Wide streams ---------------------------------------------------------------------------------

int stream_wide(const char* dir) {
  const char* path = in(dir, "large.txt");
  FILE* f = fopen(path, "w+");
  CHECK(fwide(f, 0) == 0 && fputwc(L'\u00e9', f) == 0xe9 && fwide(f, 0) == 1 && fwide(f, -1) == 1);
  CHECK(fputws(L"t\u00e9\n\U0001f600", f) == 0 && fwprintf(f, L"%ls %s %d\n", L"\u00e0", "\xc3\xa9", 5) == 6);
  CHECK(fflush(f) == 0 && holds(path, "\xc3\xa9t\xc3\xa9\n\xf0\x9f\x98\x80\xc3\xa0 \xc3\xa9 5\n"));
  rewind(f);
  wchar_t b[16];
  CHECK(fgetwc(f) == 0xe9 && ungetwc(L'E', f) == L'E' && ungetwc(L'F', f) == WEOF && fgetws(b, 16, f) && !wcscmp(b, L"Et\u00e9\n"));
  CHECK(fgetws(b, 3, f) && !wcscmp(b, L"\U0001f600\u00e0") && fgetws(b, 16, f) && !wcscmp(b, L" \u00e9 5\n") && !fgetws(b, 16, f) && feof(f));
  CHECK(ungetwc(WEOF, f) == WEOF && ungetwc(L'z', f) == L'z' && !feof(f) && fgetwc(f) == L'z');
  errno = 0;
  CHECK(!fgetws(b, 0, f) && errno == EINVAL);
  fclose(f);
  f = fopen(path, "w+");
  fputs("a\xff" "b", f);
  rewind(f);
  errno = 0;
  CHECK(fwide(f, 0) == -1 && fgetwc(f) == L'a' && fgetwc(f) == WEOF && errno == EILSEQ && ferror(f) && !feof(f));
  errno = 0;
  CHECK(fputwc((wchar_t)0x7fffffff, f) == WEOF && errno == EILSEQ);
  CHECK(fclose(f) == 0 && unlink(g_path) == 0);
  return 0;
}

// --- scanf ----------------------------------------------------------------------------------------

int scan_text(const char* dir) {
  int i = 0, j = 0, n = 0;
  char s[16], *m = NULL;
  wchar_t w[16];
  double d = 0;
  CHECK(sscanf("12 ab 3.5 0x1f", "%d %s %lf %i%n", &i, s, &d, &j, &n) == 4 && i == 12 && !strcmp(s, "ab") && d == 3.5 && j == 31 && n == 14);
  CHECK(sscanf("\xc3\xa9t\xc3\xa9 x", "%ls %ms", w, &m) == 2 && !wcscmp(w, L"\u00e9t\u00e9") && !strcmp(m, "x"));
  free(m);
  FILE* f = fopen(in(dir, "lu.txt"), "w+");
  fputs("7;8\nfin 1e+", f);
  rewind(f);
  CHECK(fscanf(f, "%d;%d %3[a-z]", &i, &j, s) == 3 && i == 7 && j == 8 && !strcmp(s, "fin"));
  CHECK(fscanf(f, "%lf", &d) == 1 && d == 1 && fgetc(f) == 'e' && fclose(f) == 0);

  CHECK(swscanf(L"12 \u00e9t\u00e9 3.5 un", L"%d %s %lf %ls%n", &i, s, &d, w, &n) == 4);
  CHECK(i == 12 && !strcmp(s, "\xc3\xa9t\xc3\xa9") && d == 3.5 && !wcscmp(w, L"un") && n == 10);  // without the spaces
  CHECK(swscanf(L"\u00e9\u00e0b-", L"%l[\u00e0-\u00ff]%c", w, s) == 2 && !wcscmp(w, L"\u00e9\u00e0") && s[0] == 'b');
  CHECK(swscanf(L"\u00e9\u00e9\u00e9", L"%5s", s) == 1 && !strcmp(s, "\xc3\xa9\xc3\xa9"));
  CHECK(swscanf(L"abc", L"%*l[^c]%lc", w) == 1 && w[0] == L'c');
  CHECK(swscanf(L"", L"%d", &i) == EOF && swscanf(L"x", L"%d", &i) == 0 && swscanf(L"0b101 077", L"%i %i", &i, &j) == 2 && i == 5 && j == 63);
  f = fopen(g_path, "w+");
  CHECK(fputws(L"\u00e9 = 42; 1.5", f) == 0);
  rewind(f);
  CHECK(fwscanf(f, L"%lc = %d; %lf", w, &i, &d) == 3 && w[0] == L'\u00e9' && i == 42 && d == 1.5);
  CHECK(fwide(f, 0) == 1 && fclose(f) == 0 && unlink(g_path) == 0);
  return 0;
}
