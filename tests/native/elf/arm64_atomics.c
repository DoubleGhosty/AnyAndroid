// AArch64 atomics and host function pointers (runtime/arm64, ADR-013, A4): LDXR/STXR loops
// (armv8-a, no outline atomics) and the ARMv8.1 LSE instructions (LDADDAL, SWPAL, CASAL, CASP,
// LDSMAX, LDCLR) run by several threads at once, and calls of host functions through plain pointers
// (a JNI-like table of the host).
typedef unsigned long size_t;

void add_exclusive(long* counter, long n) {
  for (long i = 0; i < n; ++i) __atomic_fetch_add(counter, 1, __ATOMIC_SEQ_CST);  // LDAXR/STLXR
}

void add_lse(long* counter, long n) {
  for (long i = 0; i < n; ++i) {
    long one = 1, old;
    __asm__ volatile(".arch_extension lse\n ldaddal %x1, %x0, [%x2]" : "=r"(old) : "r"(one), "r"(counter) : "memory");
  }
}

void add_cas(int* counter, long n) {
  for (long i = 0; i < n; ++i) {
    int old = *(volatile int*)counter, seen;
    for (;;) {
      seen = old;
      __asm__ volatile(".arch_extension lse\n casal %w0, %w2, [%x1]" : "+r"(seen) : "r"(counter), "r"(old + 1) : "memory");
      if (seen == old) break;
      old = seen;
    }
  }
}

// The other sizes of exclusive accesses: bytes and half-words next to each other in one word, and pairs.
void add_small(unsigned char* bytes, unsigned short* halves, long n) {
  for (long i = 0; i < n; ++i) {
    __atomic_fetch_add(&bytes[i & 3], 1, __ATOMIC_SEQ_CST);
    __atomic_fetch_add(&halves[i & 1], 1, __ATOMIC_SEQ_CST);
  }
}
// The number of times a pair was read whose halves differ.
long add_pair(long* pair, long n) {
  long torn = 0;
  for (long i = 0; i < n; ++i) {
    long low, high;
    int failed;
    do {
      __asm__ volatile("ldaxp %0, %1, [%2]" : "=&r"(low), "=&r"(high) : "r"(pair) : "memory");
      __asm__ volatile("stlxp %w0, %1, %2, [%3]" : "=&r"(failed) : "r"(low + 1), "r"(high + 1), "r"(pair) : "memory");
    } while (failed);
    torn += low != high;
  }
  return torn;
}

// Store buffering: each side writes the round to its word (STLR), then reads the other's (LDAR). Of two rounds, one
// at least sees the other: a load does not pass the store before it.
void store_then_load(int* mine, const int* other, int* seen, int n) {
  for (int i = 1; i <= n; ++i) {
    __atomic_store_n(mine, i, __ATOMIC_SEQ_CST);
    seen[i - 1] = __atomic_load_n(other, __ATOMIC_SEQ_CST);
  }
}
// The same with an exclusive store, whose STLXR orders as STLR does.
void exchange_then_load(int* mine, const int* other, int* seen, int n) {
  for (int i = 1; i <= n; ++i) {
    __atomic_exchange_n(mine, i, __ATOMIC_SEQ_CST);
    seen[i - 1] = __atomic_load_n(other, __ATOMIC_SEQ_CST);
  }
}

// Ordered and exclusive loads only read: they work where nothing can be written.
long ordered_loads(const long* p) {
  long sum = __atomic_load_n(p, __ATOMIC_SEQ_CST) + __atomic_load_n((const int*)p, __ATOMIC_ACQUIRE) +
             __atomic_load_n((const short*)p, __ATOMIC_ACQUIRE) + __atomic_load_n((const char*)p, __ATOMIC_ACQUIRE);
  long a, b, c;
  __asm__ volatile("ldaxr %0, [%1]\n clrex" : "=r"(a) : "r"(p) : "memory");
  __asm__ volatile("ldaxp %0, %1, [%2]\n clrex" : "=&r"(b), "=&r"(c) : "r"(p) : "memory");
  return sum + a + b + c;
}

long lse_misc(long* v) {
  long r = 0, old;
  long big = 100, mask = 0xF0;
  __asm__ volatile(".arch_extension lse\n ldsmaxal %x1, %x0, [%x2]" : "=r"(old) : "r"(big), "r"(v) : "memory");
  r += old;  // v[0] was 7: now 100
  __asm__ volatile(".arch_extension lse\n ldclral %x1, %x0, [%x2]" : "=r"(old) : "r"(mask), "r"(v + 1) : "memory");
  r += old;  // v[1] was 0xFF: now 0x0F
  long seven = 7;
  __asm__ volatile(".arch_extension lse\n swpal %x1, %x0, [%x2]" : "=r"(old) : "r"(seven), "r"(v + 2) : "memory");
  r += old;  // v[2] was 5: now 7
  register long e0 __asm__("x4") = 1, e1 __asm__("x5") = 2, n0 __asm__("x6") = 30, n1 __asm__("x7") = 40;
  __asm__ volatile(".arch_extension lse\n caspal x4, x5, x6, x7, [%x2]" : "+r"(e0), "+r"(e1) : "r"(v + 4), "r"(n0), "r"(n1) : "memory");
  return r + e0 + e1;  // v[4], v[5] were 1, 2: now 30, 40
}

struct Table {
  long (*add)(long, long);
  double (*scale)(double, long);
};
long table_add(const struct Table* t, long a, long b) { return t->add(a, b); }
double table_scale_fixed(const struct Table* t) { return t->scale(2.5, 4); }

// Code written by the guest (a JIT): runs `code`, rewrites its first instruction to
// MOV W0, #2, cleans and invalidates the line (DC CVAU, IC IVAU, DSB, ISB), runs it again.
long rewrite_code(unsigned* code) {
  long (*fn)(void) = (long (*)(void))code;
  long first = fn();
  code[0] = 0x52800040u;  // MOV W0, #2
  __asm__ volatile("dc cvau, %0\n dsb ish\n ic ivau, %0\n dsb ish\n isb" : : "r"(code) : "memory");
  return first * 10 + fn();
}
