// Library loaded by the unit tests of runtime/elf (test_elf.cpp), built by clang and lld for
// x86_64-linux-android in several layouts (Android packed relocations, RELR, plain RELA; GNU and
// System V hash tables). Its functions follow the System V AMD64 convention.
#include <stdarg.h>

extern int dep_value(void);
extern int dep_data;
extern int host_add(int a, int b);                         // supplied by the host
extern int host_format(char* out, const char* fmt, ...);   // variadic, supplied by the host
extern int missing_weak(void) __attribute__((weak));       // defined nowhere

// volatile: clang would otherwise run the constructors at compile time.
static volatile int counter = 40;
static volatile int order[4];
static volatile int norder;
__attribute__((constructor(101))) static void first(void) { order[norder++] = 1; counter = counter + 1; }
__attribute__((constructor(102))) static void second(void) { order[norder++] = 2; }

int answer(void) { return counter + 1; }
int (*fp)(void) = answer;    // relative relocation
int* dep_ptr = &dep_data;    // absolute relocation to another library
static const char* const words[] = {"un", "deux", "trois", "quatre", "cinq", "six", "sept", "huit",
                                    "neuf", "dix", "onze", "douze", "treize", "quatorze", "quinze"};

int call_through(void) { return fp(); }
int use_dep(void) { return dep_value() + *dep_ptr; }
int use_host(int a, int b) { return host_add(a, b); }
int has_weak(void) { return missing_weak ? 1 : 0; }
int init_order(void) { return order[0] * 10 + order[1]; }
const char* word(int i) { return words[i]; }
double scale(double x, int n) { return x * n; }
long sum9(long a, long b, long c, long d, long e, long f, long g, long h, long i) {
  return a + 2 * b + 3 * c + 4 * d + 5 * e + 6 * f + 7 * g + 8 * h + 9 * i;
}
int sum_va(int n, ...) {
  va_list ap;
  va_start(ap, n);
  int s = 0;
  for (int i = 0; i < n; ++i) s += va_arg(ap, int);
  va_end(ap);
  return s;
}
int format(char* out, int v) { return host_format(out, "v=%d", v); }
