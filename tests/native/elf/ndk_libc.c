// libc beyond the usual functions (test_bionic.cpp, test_arm64.cpp), called as a library of the
// NDK calls them, on x86_64 and on arm64. Declarations and expected results are bionic's
// (android-17.0.0_r1). Each function returns 0, or the line of the first check that failed.
#include <stddef.h>
#include <stdint.h>

#define CHECK(c) do { if (!(c)) return __LINE__; } while (0)
#define COUNT(a) (sizeof(a) / sizeof((a)[0]))
enum { E2BIG = 7, EBADF = 9, EINVAL = 22, ERANGE = 34, EILSEQ = 84 };
#define WEOF 0xffffffffu

extern int* __errno(void);
#define errno (*__errno())
extern size_t strlen(const char*);
extern int strcmp(const char*, const char*), memcmp(const void*, const void*, size_t);
extern void *memset(void*, int, size_t), free(void*);

// --- wchar.h: strings -----------------------------------------------------------------------------

extern size_t wcslen(const wchar_t*), wcsnlen(const wchar_t*, size_t);
extern int wcscmp(const wchar_t*, const wchar_t*), wcsncmp(const wchar_t*, const wchar_t*, size_t);
extern int wcscoll(const wchar_t*, const wchar_t*);
extern int wcscasecmp(const wchar_t*, const wchar_t*), wcsncasecmp(const wchar_t*, const wchar_t*, size_t);
extern wchar_t *wcscpy(wchar_t*, const wchar_t*), *wcpcpy(wchar_t*, const wchar_t*);
extern wchar_t *wcsncpy(wchar_t*, const wchar_t*, size_t), *wcpncpy(wchar_t*, const wchar_t*, size_t);
extern wchar_t *wcscat(wchar_t*, const wchar_t*), *wcsncat(wchar_t*, const wchar_t*, size_t);
extern size_t wcslcpy(wchar_t*, const wchar_t*, size_t), wcslcat(wchar_t*, const wchar_t*, size_t);
extern size_t wcsxfrm(wchar_t*, const wchar_t*, size_t);
extern wchar_t *wcschr(const wchar_t*, wchar_t), *wcsrchr(const wchar_t*, wchar_t);
extern size_t wcsspn(const wchar_t*, const wchar_t*), wcscspn(const wchar_t*, const wchar_t*);
extern wchar_t *wcspbrk(const wchar_t*, const wchar_t*), *wcsstr(const wchar_t*, const wchar_t*);
extern wchar_t *wcstok(wchar_t*, const wchar_t*, wchar_t**), *wcsdup(const wchar_t*);
extern wchar_t *wmemcpy(wchar_t*, const wchar_t*, size_t), *wmempcpy(wchar_t*, const wchar_t*, size_t);
extern wchar_t *wmemmove(wchar_t*, const wchar_t*, size_t), *wmemset(wchar_t*, wchar_t, size_t);
extern wchar_t* wmemchr(const wchar_t*, wchar_t, size_t);
extern int wmemcmp(const wchar_t*, const wchar_t*, size_t);
extern intmax_t wcstoimax(const wchar_t*, wchar_t**, int);
extern uintmax_t wcstoumax(const wchar_t*, wchar_t**, int);

int wide_strings(void) {
  wchar_t b[16];
  CHECK(wcslen(L"a\u00e9\U0001f600") == 3 && wcsnlen(L"abcd", 2) == 2 && wcsnlen(L"a", 9) == 1);
  CHECK(wcscpy(b, L"un") == b && !wcscmp(b, L"un") && wcpcpy(b, L"deux") == b + 4 && !b[4]);
  wmemset(b, L'z', 16);
  CHECK(wcsncpy(b, L"ab", 4) == b && b[1] == L'b' && !b[2] && !b[3] && b[4] == L'z');
  CHECK(wcpncpy(b, L"abcdef", 3) == b + 3 && b[3] == 0 && wcpncpy(b, L"x", 3) == b + 1 && !b[2]);
  CHECK(wcscpy(b, L"ab") && wcscat(b, L"cd") == b && wcsncat(b, L"efgh", 2) == b && !wcscmp(b, L"abcdef"));
  CHECK(wcslcpy(b, L"abcdef", 4) == 6 && !wcscmp(b, L"abc") && wcslcpy(b, L"xy", 0) == 2 && b[0] == L'a');
  CHECK(wcslcat(b, L"defg", 6) == 7 && !wcscmp(b, L"abcde") && wcslcat(b, L"xyz", 2) == 5 && !wcscmp(b, L"abcde"));
  CHECK(wcsxfrm(b, L"tri", 16) == 3 && !wcscmp(b, L"tri"));
  CHECK(wcscmp(L"a", L"b") < 0 && wcscmp(L"b", L"a") > 0 && !wcsncmp(L"abc", L"abd", 2) && wcsncmp(L"abc", L"abd", 3) < 0);
  CHECK(!wcscoll(L"\u00e9", L"\u00e9") && wcscoll(L"z", L"\u00e9") < 0);
  CHECK(!wcscasecmp(L"\u00c9T\u00c9", L"\u00e9t\u00e9") && wcscasecmp(L"a", L"B") < 0 && !wcsncasecmp(L"ABx", L"aby", 2));
  const wchar_t* s = L"abcabc";
  CHECK(wcschr(s, L'c') == s + 2 && wcschr(s, 0) == s + 6 && !wcschr(s, L'z') && wcsrchr(s, L'a') == s + 3);
  CHECK(wcsspn(s, L"ba") == 2 && wcscspn(s, L"c") == 2 && wcspbrk(s, L"zc") == s + 2 && !wcspbrk(s, L"z"));
  CHECK(wcsstr(s, L"ca") == s + 2 && wcsstr(s, L"") == s && !wcsstr(s, L"cc") && !wcsstr(L"", L"a"));
  wchar_t list[] = L",,un,deux,,", *rest;
  CHECK(!wcscmp(wcstok(list, L",", &rest), L"un") && !wcscmp(wcstok(NULL, L",", &rest), L"deux"));
  CHECK(!wcstok(NULL, L",", &rest) && !wcstok(NULL, L",", &rest));
  wchar_t* copy = wcsdup(L"copie");
  CHECK(copy && !wcscmp(copy, L"copie"));
  free(copy);
  CHECK(wmemcpy(b, L"abcd", 4) == b && wmempcpy(b, L"xy", 2) == b + 2 && !wmemcmp(b, L"xycd", 4));
  CHECK(wmemmove(b + 1, b, 3) == b + 1 && !wmemcmp(b, L"xxyc", 4) && wmemcmp(L"a", L"b", 1) < 0);
  CHECK(wmemchr(b, L'c', 4) == b + 3 && !wmemchr(b, L'c', 3));
  wchar_t* end;
  CHECK(wcstoimax(L" -0x1fz", &end, 0) == -31 && *end == L'z' && wcstoumax(L"0b101", NULL, 0) == 5);
  errno = 0;
  CHECK(wcstoimax(L"9223372036854775808", NULL, 10) == INTMAX_MAX && errno == ERANGE);
  return 0;
}

// --- wctype.h, wcwidth ----------------------------------------------------------------------------

typedef unsigned wint;
typedef long wctype_type;
typedef const void* wctrans_type;
extern int iswalpha(wint), iswalnum(wint), iswdigit(wint), iswxdigit(wint), iswupper(wint), iswlower(wint);
extern int iswspace(wint), iswblank(wint), iswcntrl(wint), iswgraph(wint), iswprint(wint), iswpunct(wint);
extern wint towlower(wint), towupper(wint), towctrans(wint, wctrans_type), towctrans_l(wint, wctrans_type, void*);
extern wctype_type wctype(const char*), wctype_l(const char*, void*);
extern wctrans_type wctrans(const char*);
extern int iswctype(wint, wctype_type), iswctype_l(wint, wctype_type, void*);
extern int wcwidth(wchar_t), wcswidth(const wchar_t*, size_t);

int wide_classes(void) {
  CHECK(iswalpha(L'a') && !iswalpha(L'1') && iswalpha(0xe9) && iswalpha(0x4e2d) && !iswalpha(0x20ac));
  CHECK(iswdigit(L'7') && !iswdigit(L'a') && iswalnum(L'7') && iswalnum(0x3b1) && !iswalnum(L'_'));
  CHECK(iswxdigit(L'F') && iswxdigit(L'f') && !iswxdigit(L'g') && !iswxdigit(L'@'));
  CHECK(iswupper(0xc9) && !iswupper(0xe9) && iswlower(0xe9) && !iswlower(0xc9) && !iswlower(L'1'));
  CHECK(iswspace(L' ') && iswspace(L'\v') && iswspace(0x3000) && !iswspace(L'x') && iswblank(L'\t') && !iswblank(L'\n'));
  CHECK(iswcntrl(0) && iswcntrl(0x7f) && iswcntrl(0x85) && !iswcntrl(L' '));
  CHECK(iswgraph(L'!') && !iswgraph(L' ') && iswgraph(0xe9) && iswprint(L' ') && !iswprint(L'\n') && iswprint(0x4e2d));
  CHECK(iswpunct(L'!') && !iswpunct(L'a') && !iswpunct(L' ') && iswpunct(0x2019 - 1 + 8) /* U+2020 */);
  CHECK(!iswalpha(WEOF) && !iswspace(WEOF) && !iswprint(WEOF));
  CHECK(towupper(0xe9) == 0xc9 && towlower(0xc9) == 0xe9 && towupper(L'a') == L'A' && towlower(L'1') == L'1');
  CHECK(towupper(0x10428) == 0x10400 && towlower(0x3a3) == 0x3c3);
  static const char* const names[] = {"alnum", "alpha", "blank", "cntrl", "digit", "graph",
                                      "lower", "print", "punct", "space", "upper", "xdigit"};
  static const wchar_t inside[] = L"1a\t\n2!b c \x44" L"e";
  for (size_t i = 0; i < COUNT(names); ++i) CHECK(wctype(names[i]) == (long)i + 1);
  CHECK(iswctype(L'1', wctype("alnum")) && iswctype(inside[1], wctype("alpha")) && !iswctype(L'a', wctype("digit")));
  CHECK(!wctype("autre") && !iswctype(L'a', 0) && !iswctype(L'a', 99) && wctype_l("upper", NULL) == 11 && iswctype_l(L'A', 11, NULL));
  CHECK(towctrans(L'a', wctrans("toupper")) == L'A' && towctrans_l(L'A', wctrans("tolower"), NULL) == L'a');
  errno = 0;
  CHECK(!wctrans("autre") && errno == EINVAL);
  errno = 0;
  CHECK(!towctrans(0, NULL) && errno == EINVAL);
  CHECK(wcwidth(L'a') == 1 && wcwidth(0) == 0 && wcwidth(L'\n') == -1 && wcwidth(0x4e2d) == 2 && wcwidth(0x301) == 0);
  CHECK(wcwidth(0x200b) == 0 && wcwidth(0xad) == 1 && wcwidth(0xac00) == 2 && wcwidth(0xe9) == 1 && wcwidth(0x1f600) == 2);
  CHECK(wcswidth(L"a\u4e2de\u0301", 9) == 4 && wcswidth(L"abc", 2) == 2 && wcswidth(L"a\n", 9) == -1);
  return 0;
}

// --- Conversions: stdlib.h, wchar.h, uchar.h, iconv.h, langinfo.h ---------------------------------

typedef struct { unsigned char seq[4], reserved[4]; } state;
struct tm {
  int tm_sec, tm_min, tm_hour, tm_mday, tm_mon, tm_year, tm_wday, tm_yday, tm_isdst;
  long tm_gmtoff;
  const char* tm_zone;
};
extern size_t mbstowcs(wchar_t*, const char*, size_t), wcstombs(char*, const wchar_t*, size_t);
extern int wctomb(char*, wchar_t), mblen(const char*, size_t);
extern size_t mbrtoc16(uint16_t*, const char*, size_t, state*), c16rtomb(char*, uint16_t, state*);
extern size_t wcsftime(wchar_t*, size_t, const wchar_t*, const struct tm*);
extern char *nl_langinfo(int), *nl_langinfo_l(int, void*);
extern void *newlocale(int, const char*, void*), *uselocale(void*);
extern void freelocale(void*);
extern void* iconv_open(const char*, const char*);
extern size_t iconv(void*, char**, size_t*, char**, size_t*);
extern int iconv_close(void*);
extern int strcasecmp_l(const char*, const char*, void*);
extern char* strerror_l(int, void*);

// One conversion of `in` (n bytes) to `size` bytes at most: what iconv returns; the lengths left.
static size_t convert(const char* to, const char* from, const char* in, size_t* n, char* out, size_t* size) {
  void* c = iconv_open(to, from);
  if (c == (void*)-1) return 77777;
  char* source = (char*)in;
  size_t r = iconv(c, &source, n, &out, size);
  const int error = errno;
  if (iconv_close(c)) return 88888;
  errno = error;
  return r;
}

int conversions(void) {
  wchar_t w[16];
  char b[32];
  CHECK(mbstowcs(w, "a\xc3\xa9\xf0\x9f\x98\x80", 16) == 3 && w[1] == 0xe9 && w[2] == 0x1f600 && !w[3]);
  CHECK(mbstowcs(NULL, "a\xc3\xa9", 0) == 2 && mbstowcs(w, "\xff", 16) == (size_t)-1 && errno == EILSEQ);
  CHECK(wcstombs(b, L"\u00e9\u20ac", 32) == 5 && !strcmp(b, "\xc3\xa9\xe2\x82\xac") && wcstombs(NULL, L"\u20ac", 0) == 3);
  CHECK(wctomb(NULL, 0) == 0 && wctomb(b, 0x20ac) == 3 && !memcmp(b, "\xe2\x82\xac", 3) && wctomb(b, 0x7fffffff) == -1);
  CHECK(mblen("\xc3\xa9", 2) == 2 && mblen("", 1) == 0 && mblen("\xff", 1) == -1);

  state st;
  memset(&st, 0, sizeof st);
  uint16_t u = 0;
  CHECK(mbrtoc16(&u, "\xf0\x9f\x98\x80", 4, &st) == 4 && u == 0xd83d && mbrtoc16(&u, "", 1, &st) == (size_t)-3 && u == 0xde00);
  CHECK(mbrtoc16(&u, "\xe2\x82\xac", 3, &st) == 3 && u == 0x20ac && mbrtoc16(&u, "\xe2", 1, &st) == (size_t)-2);
  CHECK(mbrtoc16(&u, "\x82\xac", 2, &st) == 2 && u == 0x20ac);
  CHECK(c16rtomb(b, 0xd83d, &st) == 0 && c16rtomb(b, 0xde00, &st) == 4 && !memcmp(b, "\xf0\x9f\x98\x80", 4));
  CHECK(c16rtomb(b, 0xe9, &st) == 2 && c16rtomb(b, 0xde00, &st) == (size_t)-1 && errno == EINVAL);

  struct tm t = {.tm_sec = 5, .tm_min = 4, .tm_hour = 3, .tm_mday = 2, .tm_year = 126, .tm_wday = 5, .tm_yday = 1};
  CHECK(wcsftime(w, 16, L"\u00e9 %d/%m %H", &t) == 10 && !wcscmp(w, L"\u00e9 02/01 03"));
  CHECK(wcsftime(w, 3, L"%Y", &t) == 0);

  CHECK(!strcmp(nl_langinfo(8), "Sunday") && !strcmp(nl_langinfo(33), "December") && !strcmp(nl_langinfo(51), "."));
  CHECK(!strcmp(nl_langinfo(2), "%F %T %z") && !strcmp(nl_langinfo(0), "") && !strcmp(nl_langinfo(56), ""));
  CHECK(!strcmp(nl_langinfo_l(53, NULL), "^[yY]") && !strcmp(nl_langinfo(1), "UTF-8"));
  void *posix = newlocale(0x1fbf, "C", NULL), *before = uselocale(posix);
  CHECK(posix && !strcmp(nl_langinfo(1), "ASCII"));
  uselocale(before);
  freelocale(posix);
  CHECK(!strcasecmp_l("ABC", "abc", NULL) && !strcmp(strerror_l(2, NULL), "No such file or directory"));

  size_t n = 5, size = 32;
  CHECK(convert("UTF-16LE", "utf8", "a\xf0\x9f\x98\x80", &n, b, &size) == 0 && !n && size == 26);
  CHECK(!memcmp(b, "a\0\x3d\xd8\0\xde", 6));
  n = 4, size = 32;
  CHECK(convert("UTF-8", "UTF-16BE", "\x20\xac\0a", &n, b, &size) == 0 && size == 28 && !memcmp(b, "\xe2\x82\xac" "a", 4));
  n = 4, size = 32;
  CHECK(convert("WCHAR_T", "UTF-32BE", "\0\1\xf6\0", &n, b, &size) == 0 && !memcmp(b, "\0\xf6\1\0", 4));
  n = 4, size = 32;
  CHECK(convert("ASCII", "UTF-8", "a\xc3\xa9" "b", &n, b, &size) == (size_t)-1 && errno == EILSEQ && n == 3 && size == 31);
  n = 4, size = 32;
  CHECK(convert("ASCII//TRANSLIT", "UTF-8", "a\xc3\xa9" "b", &n, b, &size) == 1 && size == 29 && !memcmp(b, "a?b", 3));
  n = 4, size = 32;
  CHECK(convert("us-ascii//IGNORE", "UTF-8", "a\xc3\xa9" "b", &n, b, &size) == (size_t)-1 && errno == EILSEQ && !n);
  CHECK(size == 30 && !memcmp(b, "ab", 2));
  n = 2, size = 1;
  CHECK(convert("UTF-8", "ASCII", "ab", &n, b, &size) == (size_t)-1 && errno == E2BIG && n == 1 && !size);
  n = 2, size = 32;
  CHECK(convert("UTF-8", "UTF-8", "a\xc3", &n, b, &size) == (size_t)-1 && errno == EINVAL && n == 1);
  CHECK(iconv_open("latin1", "UTF-8") == (void*)-1 && errno == EINVAL);
  CHECK(iconv((void*)-1, NULL, NULL, NULL, NULL) == (size_t)-1 && errno == EBADF && iconv_close((void*)-1) == -1);
  return 0;
}

// --- The functions behind old headers' math macros -------------------------------------------------

extern int __fpclassify(double), __fpclassifyf(float), __fpclassifyl(long double);
extern int __isfinite(double), __isfinitef(float), __isfinitel(long double), isinf(double), __isinff(float);
extern int isnan(double), isnanf(float), __isnanl(long double), __isnormal(double), __isnormalf(float), __isnormall(long double);

int number_classes(void) {
  const volatile double zero = 0, one = 1, huge = 1e300;
  const volatile float zerof = 0, tinyf = 1e-40f;
  enum { INFINITE = 1, NOT = 2, NORMAL = 4, SUBNORMAL = 8, ZERO = 16 };
  CHECK(__fpclassify(one) == NORMAL && __fpclassify(-zero) == ZERO && __fpclassify(5e-324) == SUBNORMAL);
  CHECK(__fpclassify(one / zero) == INFINITE && __fpclassify(zero / zero) == NOT);
  CHECK(__fpclassifyf(tinyf) == SUBNORMAL && __fpclassifyf(1.0f) == NORMAL && __fpclassifyf(zerof) == ZERO);
  CHECK(__fpclassifyl(1.0L) == NORMAL && __fpclassifyl(1e-4940L) == SUBNORMAL && __fpclassifyl(0.0L) == ZERO);
  CHECK(__fpclassifyl(__builtin_infl()) == INFINITE && __fpclassifyl(__builtin_nanl("")) == NOT);
  CHECK(__isfinite(huge) && !__isfinite(huge * huge) && __isfinitef(tinyf) && !__isfinitel(__builtin_infl()));
  CHECK(isinf(-huge * huge) && !isinf(huge) && __isinff(1.0f / zerof) && !isinf(zero / zero));
  CHECK(isnan(zero / zero) && !isnan(huge * huge) && isnanf(zerof / zerof) && __isnanl(__builtin_nanl("")));
  CHECK(__isnormal(one) && !__isnormal(5e-324) && !__isnormalf(tinyf) && __isnormall(1.0L) && !__isnormall(1e-4940L));
  return 0;
}
