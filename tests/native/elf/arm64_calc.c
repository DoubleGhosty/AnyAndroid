// AArch64 code without imports, run by the translator (runtime/arm64, ADR-013, A1): arithmetic,
// loops, recursion on the guest stack, memory reads and writes of the host's buffers, pointers
// fixed by R_AARCH64_RELATIVE, an indirect call, eight register arguments and a constructor.
static int values[] = {3, 5, 7};
int* table = values;  // R_AARCH64_RELATIVE
static long ready;

__attribute__((constructor)) static void init(void) { ready = 42; }

long ready_value(void) { return ready; }
long table_sum(void) { return table[0] + table[1] + table[2]; }

__attribute__((noinline)) long fib(long n) { return n < 2 ? n : fib(n - 1) + fib(n - 2); }

long sum(const int* v, long n) {
  long s = 0;
  for (long i = 0; i < n; ++i) s += v[i];
  return s;
}

void fill(long* out, long n, long seed) {
  for (long i = 0; i < n; ++i) out[i] = seed * (i + 1);
}

static long twice(long x) { return 2 * x; }
long (*volatile op)(long) = twice;  // R_AARCH64_RELATIVE to code
long apply(long x) { return op(x); }

long eight(long a, long b, long c, long d, long e, long f, long g, long h) {
  return a + 2 * b + 3 * c + 4 * d + 5 * e + 6 * f + 7 * g + 8 * h;
}

unsigned long divide(unsigned long a, unsigned long b) { return a / b; }
unsigned long mul_high(unsigned long a, unsigned long b) { return (unsigned long)(((unsigned __int128)a * b) >> 64); }
