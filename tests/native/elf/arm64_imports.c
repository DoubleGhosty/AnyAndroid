// AArch64 code calling the host (runtime/arm64, ADR-013, A2): bionic's shims through the
// translator's trampolines, AAPCS64 arguments converted to System V (integers, pointers, doubles,
// stack arguments, variadic calls), a va_list passed on to vsnprintf, results in X0 and D0, errno.
typedef unsigned long size_t;
typedef __builtin_va_list va_list;

int snprintf(char* out, size_t n, const char* fmt, ...);
int vsnprintf(char* out, size_t n, const char* fmt, va_list ap);
int sscanf(const char* s, const char* fmt, ...);
size_t strlen(const char* s);
void* malloc(size_t n);
void free(void* p);
long strtol(const char* s, char** end, int base);
double strtod(const char* s, char** end);
int* __errno(void);
double host_mix(long a, double b, long c, double d, long e, long f, long g, long h, long i, double j);

int formatted(char* out, size_t n, const char* fmt, ...) {
  va_list ap;
  __builtin_va_start(ap, fmt);
  int r = vsnprintf(out, n, fmt, ap);
  __builtin_va_end(ap);
  return r;
}

// Thirteen arguments: X0-X7, three on the stack, two doubles in D0 and D1.
int direct(char* out, size_t n) {
  return snprintf(out, n, "%d|%s|%.2f|%ld|%c|%x|%.1f|%d|%d|%d", 42, "abc", 3.14159, -7L, 'z', 255, 2.5, 1, 2, 3);
}

// Twenty-four arguments, eight of them on the stack (ten words): the ninth double before the integers
// past X7, then a long double (binary128, 16 aligned bytes).
int direct_long(char* out, size_t n) {
  return snprintf(out, n, "%g %g %g %g %g %g %g %g %g|%d %d %d %d %d %d %d %d %d %d %d|%Lg", 0.5, 1.5, 2.5, 3.5, 4.5, 5.5, 6.5, 7.5,
                  8.5, 1, 2, 3, 4, 5, 6, 7, 8, 9, 10, 11, 12.25L);
}
// Positions, in a call without a va_list.
int direct_positional(char* out, size_t n) { return snprintf(out, n, "%2$s %1$d %2$s", 7, "seven"); }

// A JNI function as C code calls it, (*env)->CallLongMethod(env, object, method, ...): twenty-two
// arguments of the method, nine of them doubles.
long call_method(long (*call)(void* env, void* object, void* method, ...), void* method) {
  return call((void*)10, (void*)20, method, 1L, 2L, 3L, 4L, 5L, 6L, 7L, 8L, 9L, 10L, 11L, 12L, 0.5, 1.5, 2.5, 3.5, 4.5, 5.5,
              6.5, 7.5, 8.5, 13L);
}

// Through a va_list: integers past the registers, doubles, a width from `*`.
int through_va_list(char* out, size_t n) {
  return formatted(out, n, "%s=%*d %.3f %lld %g %u %d %d %d %d", "v", 5, 12, 0.125, -9000000000LL, 1e-3, 7u, 1, 2, 3, 4);
}

long count(const char* s) { return (long)strlen(s); }

long heap(void) {
  unsigned char* p = malloc(1000);
  if (!p) return -1;
  long s = 0;
  for (int i = 0; i < 1000; ++i) p[i] = (unsigned char)i;
  for (int i = 0; i < 1000; ++i) s += p[i];
  free(p);
  return s;
}

int range_errno(void) {
  *__errno() = 0;
  strtol("999999999999999999999999", 0, 10);
  return *__errno();
}

double parse(const char* s) { return strtod(s, 0); }

double mix(void) { return host_mix(1, 2.5, 3, 4.5, 5, 6, 7, 8, 9, 10.5); }

int scan(const char* s, int* a, char* word, double* d) { return sscanf(s, "%d %15s %lf", a, word, d); }

// Positional arguments through a va_list: `%n$` out of order, a width named by `*n$`, a position
// used twice, doubles among integers, a long double.
int positional(char* out, size_t n) {
  return formatted(out, n, "%2$s-%1$d-%3$.2f-%4$*5$d|%1$d|%6$Lg", 7, "seven", 2.5, 42, 6, 1.5L);
}

typedef __WCHAR_TYPE__ wchar_t;
int vswprintf(wchar_t* out, size_t n, const wchar_t* fmt, va_list ap);
static int wide_formatted(wchar_t* out, size_t n, const wchar_t* fmt, ...) {
  va_list ap;
  __builtin_va_start(ap, fmt);
  int r = vswprintf(out, n, fmt, ap);
  __builtin_va_end(ap);
  return r;
}
int positional_wide(wchar_t* out, size_t n) { return wide_formatted(out, n, L"%2$d:%1$s:%3$.1f", "a", 2, 0.5); }
