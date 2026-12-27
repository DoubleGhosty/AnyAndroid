// The faults of AArch64 code as signals, and the signals that stop its threads (test_arm64.cpp; runtime/arm64,
// bionic/signals.cpp): what Linux arm64 delivers (arch/arm64/kernel/signal.c, arch/arm64/mm/fault.c), with the
// ucontext_t of bionic's sys/ucontext.h. Each function returns 0, or the line of the first check that failed.
#include <stddef.h>
#include <stdint.h>

#define CHECK(c) do { if (!(c)) return __LINE__; } while (0)
enum { SIGILL = 4, SIGTRAP = 5, SIGBUS = 7, SIGSEGV = 11, SIGUSR1 = 10, SIGUSR2 = 12, SIGXCPU = 24, SIGPWR = 30 };
enum { SEGV_MAPERR = 1, SEGV_ACCERR = 2, SA_SIGINFO = 4, SA_ONSTACK = 0x08000000, EPERM = 1 };
enum { PROT_READ = 1, PROT_WRITE = 2, PROT_EXEC = 4, MAP_SHARED = 1, MAP_FIXED = 0x10, MAP_PRIVATE_ANONYMOUS = 0x22 };

struct siginfo { int signo, error, code, pad; void* address; char rest[104]; };
struct stack { void* sp; int flags; size_t size; };
struct ucontext {
  unsigned long flags;
  struct ucontext* link;
  struct stack stack;
  unsigned long mask;
  char padding[120];
  unsigned long fault_address __attribute__((aligned(16)));
  unsigned long regs[31], sp, pc, pstate;
  unsigned char reserved[4096] __attribute__((aligned(16)));
};
struct fpsimd { unsigned magic, size, fpsr, fpcr; unsigned long v[32][2]; };
struct esr { unsigned magic, size; unsigned long esr; };
_Static_assert(offsetof(struct ucontext, regs) == 184 && sizeof(struct ucontext) == 4560 && sizeof(struct fpsimd) == 528, "layouts");
typedef void (*handler)(int, struct siginfo*, struct ucontext*);
struct sigaction { int flags; handler handler; unsigned long mask; void (*restorer)(void); };
struct attributes { unsigned flags; void* stack_base; size_t stack_size, guard; int policy, priority; char reserved[16]; };

extern int* __errno(void);
extern int sigaction(int, const struct sigaction*, struct sigaction*), sigaltstack(const struct stack*, struct stack*);
extern int sigprocmask(int, const unsigned long*, unsigned long*), sigsuspend(const unsigned long*), raise(int);
extern int sigsetjmp(long*, int) __attribute__((returns_twice));
extern void siglongjmp(long*, int) __attribute__((noreturn));
extern void* mmap(void*, size_t, int, int, int, long);
extern int munmap(void*, size_t), mprotect(void*, size_t, int);
extern int memfd_create(const char*, unsigned), ftruncate(int, long), close(int);
extern int pthread_create(long*, const void*, void* (*)(void*), void*), pthread_join(long, void**), pthread_kill(long, int);
extern long pthread_self(void);
extern int pthread_getattr_np(long, struct attributes*);
extern int sem_init(int*, int, unsigned), sem_wait(int*), sem_post(int*);
extern int usleep(unsigned);
extern void qsort(void*, size_t, size_t, int (*)(const void*, const void*));

static unsigned long bit(int sig) { return 1ul << (sig - 1); }

static long g_out[32];
static volatile int g_count, g_sig, g_code;
static void* volatile g_address;
static struct ucontext g_context;  // of the last signal
static struct esr g_esr;
static struct fpsimd g_fp;

static void remember(int sig, struct siginfo* info, struct ucontext* u) {
  g_sig = sig;
  g_code = info->code;
  g_address = info->address;
  g_context = *u;
  g_fp = *(struct fpsimd*)u->reserved;
  g_esr = *(struct esr*)(u->reserved + sizeof(struct fpsimd));
  g_count = g_count + 1;
}
static void leave(int sig, struct siginfo* info, struct ucontext* u) {
  remember(sig, info, u);
  siglongjmp(g_out, 1);
}
static void skip(int sig, struct siginfo* info, struct ucontext* u) {  // the instruction gives 77
  remember(sig, info, u);
  u->pc += 4;
  u->regs[11] = 77;
}
static int handle_with(int sig, handler h, int flags, struct sigaction* old) {
  struct sigaction act = {SA_SIGINFO | flags, h, 0, NULL};
  g_count = g_sig = g_code = 0;
  return sigaction(sig, &act, old);
}

// Reads and writes of every size where there is nothing, left by siglongjmp, again and again.
#define LEFT(statement, at, status)                                                                     \
  do {                                                                                                  \
    const int before = g_count;                                                                         \
    if (!sigsetjmp(g_out, 1)) {                                                                         \
      statement;                                                                                        \
      return __LINE__;                                                                                  \
    }                                                                                                   \
    CHECK(g_count == before + 1 && g_sig == SIGSEGV && g_code == SEGV_MAPERR && g_address == (void*)(at)); \
    CHECK(g_context.fault_address == (at) && g_esr.magic == 0x45535201 && g_esr.size == 16);              \
    CHECK((g_esr.esr >> 26) == 0x24 && (g_esr.esr & 0x40) == (status));                                  \
  } while (0)
int bad_addresses(void) {
  struct sigaction old;
  CHECK(handle_with(SIGSEGV, leave, 0, &old) == 0);
  for (int round = 0; round < 20; ++round) {
    const unsigned long at = 0x1230 + 16 * round;
    unsigned long v;
    LEFT(*(volatile char*)at, at, 0);
    LEFT(*(volatile short*)at, at, 0);
    LEFT(*(volatile int*)at, at, 0);
    LEFT(*(volatile long*)at, at, 0);
    LEFT(__asm__ volatile("ldr q0, [%0]" : : "r"(at) : "v0"), at, 0);
    LEFT(__asm__ volatile("ldp x1, x2, [%0]" : : "r"(at) : "x1", "x2"), at, 0);
    LEFT(__asm__ volatile("ldr xzr, [%0]" : : "r"(at)), at, 0);
    LEFT(*(volatile char*)at = 1, at, 0x40);
    LEFT(*(volatile short*)at = 1, at, 0x40);
    LEFT(*(volatile int*)at = 1, at, 0x40);
    LEFT(*(volatile long*)at = 1, at, 0x40);
    LEFT(__asm__ volatile("str q0, [%0]" : : "r"(at)), at, 0x40);
    LEFT(__asm__ volatile("st1 {v0.4s, v1.4s}, [%0]" : : "r"(at)), at, 0x40);
    LEFT(__asm__ volatile("ldar %0, [%1]" : "=r"(v) : "r"(at)), at, 0);
    LEFT(__asm__ volatile("stlr %0, [%0]" : : "r"(at)), at, 0x40);
    LEFT(__asm__ volatile("ldxr %0, [%1]" : "=r"(v) : "r"(at)), at, 0);
  }
  // No address of a process at all (x86 gives no address for it).
  LEFT(*(volatile int*)0x00f0123456789ab0ul, 0x00f0123456789ab0ul, 0);
  return sigaction(SIGSEGV, &old, NULL) ? __LINE__ : 0;
}

// The registers of the frame are those before the instruction that faulted, whatever the block does after it, and
// what the handler writes there is what the code goes on with.
int exact_registers(void) {
  struct sigaction old;
  CHECK(handle_with(SIGSEGV, skip, 0, &old) == 0);
  unsigned long x9, x10, x11, sp, at, flags, low, high, base = 0x40;
  __asm__ volatile(
      "mov x9, #1\n mov x10, #40\n add x10, x10, x9\n mov x11, #3\n"
      "movi v9.16b, #0x5a\n mov x12, sp\n"
      "cmp x9, x10\n"                         // N
      "adr x13, 1f\n"
      "1: ldr x11, [%[base]], #8\n"           // faults: neither X11 nor the base changes
      "mov %[sp], x12\n mov %[at], x13\n"
      "cset %[flags], mi\n"
      "cmp x9, x9\n"                          // Z
      "mov %[x9], x9\n mov %[x10], x10\n mov %[x11], x11\n"
      "mov x9, #7\n mov x10, #8\n mov x11, #9\n"
      "umov %[low], v9.d[0]\n umov %[high], v9.d[1]\n movi v9.16b, #0\n"
      : [base] "+r"(base), [x9] "=&r"(x9), [x10] "=&r"(x10), [x11] "=&r"(x11), [sp] "=&r"(sp), [at] "=&r"(at),
        [flags] "=&r"(flags), [low] "=&r"(low), [high] "=&r"(high)
      :
      : "x9", "x10", "x11", "x12", "x13", "v9", "cc", "memory");
  CHECK(g_count == 1 && g_sig == SIGSEGV && g_address == (void*)0x40);
  CHECK(g_context.regs[9] == 1 && g_context.regs[10] == 41 && g_context.regs[11] == 3);
  CHECK(g_context.sp == sp && g_context.pc == at && (g_context.pstate >> 28) == 8);
  CHECK(g_fp.magic == 0x46508001 && g_fp.size == 528 && g_fp.v[9][0] == 0x5a5a5a5a5a5a5a5aul && g_fp.v[9][1] == g_fp.v[9][0]);
  CHECK(x9 == 1 && x10 == 41 && x11 == 77 && base == 0x40 && flags == 1);
  CHECK(low == 0x5a5a5a5a5a5a5a5aul && high == low);
  // A base written back twice in the block, then a fault: the frame has the value in between.
  static long data[4] = {1, 2, 3, 4};
  unsigned long p = (unsigned long)data, after, sum;
  g_count = 0;
  __asm__ volatile(
      "mov x9, %[p]\n mov x10, #0x48\n"
      "ldr x11, [x9], #8\n mov %[sum], x11\n ldr x11, [x10]\n ldr x12, [x9], #8\n add %[sum], %[sum], x12\n"
      "mov %[after], x9\n"
      : [sum] "=&r"(sum), [after] "=&r"(after)
      : [p] "r"(p)
      : "x9", "x10", "x11", "x12", "memory");
  CHECK(g_count == 1 && g_context.regs[9] == p + 8 && g_context.regs[11] == 1 && after == p + 16 && sum == 3);
  return sigaction(SIGSEGV, &old, NULL) ? __LINE__ : 0;
}

// A page made read-only: a write says SEGV_ACCERR, and goes through once the handler has given the page back
// (a garbage collector's write barrier).
static char* g_page;
static void give_back(int sig, struct siginfo* info, struct ucontext* u) {
  remember(sig, info, u);
  if (g_code == SEGV_ACCERR) mprotect(g_page, 16384, PROT_READ | PROT_WRITE);
  if (g_code == SEGV_MAPERR) u->pc += 4;
}
int protected_pages(void) {
  struct sigaction old;
  CHECK(handle_with(SIGSEGV, give_back, 0, &old) == 0);
  g_page = mmap(NULL, 16384, PROT_READ | PROT_WRITE, MAP_PRIVATE_ANONYMOUS, -1, 0);
  CHECK(g_page != (char*)-1);
  volatile long* const words = (volatile long*)g_page;
  for (int i = 0; i < 100; ++i) {
    words[i] = i;
    CHECK(mprotect(g_page, 16384, PROT_READ) == 0);
    CHECK(words[i] == i && g_count == i);
    if (i % 4 == 0) words[i] = i + 1;
    if (i % 4 == 1) __atomic_store_n(&words[i], i + 1, __ATOMIC_SEQ_CST);
    if (i % 4 == 2) __atomic_fetch_add(&words[i], 1, __ATOMIC_SEQ_CST);  // LDXR, STXR
    if (i % 4 == 3) __asm__ volatile(".arch armv8.1-a\n ldadd %0, x9, [%1]" : : "r"(1l), "r"(&words[i]) : "x9", "memory");
    CHECK(g_count == i + 1 && g_code == SEGV_ACCERR && g_address == &words[i] && (g_esr.esr & 0x40) && words[i] == i + 1);
  }
  CHECK(munmap(g_page, 16384) == 0);
  g_count = 0;
  __asm__ volatile("str xzr, [%0]" : : "r"(words) : "memory");
  CHECK(g_count == 1 && g_code == SEGV_MAPERR);
  return sigaction(SIGSEGV, &old, NULL) ? __LINE__ : 0;
}

// BRK, an undefined instruction, and branches to where there is no code.
static void back_to_caller(int sig, struct siginfo* info, struct ucontext* u) {
  remember(sig, info, u);
  u->pc = u->regs[30];
  u->regs[0] = 1234;
}
static long g_not_code[2] __attribute__((aligned(16))) = {0, 0};
int refused_instructions(void) {
  struct sigaction trap, ill, segv;
  CHECK(handle_with(SIGTRAP, skip, 0, &trap) == 0 && handle_with(SIGILL, skip, 0, &ill) == 0);
  CHECK(handle_with(SIGSEGV, back_to_caller, 0, &segv) == 0);
  unsigned long at, x11;
  __asm__ volatile("adr %0, 1f\n mov x11, #1\n 1: brk #1\n mov %1, x11" : "=&r"(at), "=&r"(x11) : : "x11");
  CHECK(g_count == 1 && g_sig == SIGTRAP && g_code == 1 && g_address == (void*)at && g_context.pc == at && x11 == 77);
  CHECK(g_context.fault_address == 0 && g_esr.magic == 0);
  __asm__ volatile("adr %0, 1f\n mov x11, #1\n 1: udf #0\n mov %1, x11" : "=&r"(at), "=&r"(x11) : : "x11");
  CHECK(g_count == 2 && g_sig == SIGILL && g_code == 1 && g_address == (void*)at && g_context.pc == at && x11 == 77);
  // An instruction that exists and that this processor does not have (SVE's CNTB): a program tries it that way.
  __asm__ volatile("adr %0, 1f\n mov x11, #1\n 1: .inst 0x0420e3eb\n mov %1, x11" : "=&r"(at), "=&r"(x11) : : "x11");
  CHECK(g_count == 3 && g_sig == SIGILL && g_address == (void*)at && x11 == 77);
  long (*volatile nowhere)(void) = NULL;
  CHECK(nowhere() == 1234 && g_count == 4 && g_sig == SIGSEGV && g_code == SEGV_MAPERR && g_address == NULL && g_context.pc == 0);
  CHECK((g_esr.esr >> 26) == 0x20);
  nowhere = (long (*)(void))0x1230;
  CHECK(nowhere() == 1234 && g_count == 5 && g_address == (void*)0x1230 && g_context.pc == 0x1230);
  nowhere = (long (*)(void))g_not_code;
  CHECK(nowhere() == 1234 && g_count == 6);
  return sigaction(SIGTRAP, &trap, NULL) || sigaction(SIGILL, &ill, NULL) || sigaction(SIGSEGV, &segv, NULL) ? __LINE__ : 0;
}

// Code the program writes and runs, as a compiler of its own does: `value` in W0, or a comparator of int.
static void write_code(unsigned* at, unsigned value) {
  at[0] = 0x52800000u | value << 5;  // mov w0, #value
  at[1] = 0xd65f03c0u;               // ret
}
static void clear_cache(void* at) {
  __asm__ volatile("dc cvau, %0\n dsb ish\n ic ivau, %0\n dsb ish\n isb" : : "r"(at) : "memory");
}
int generated_code(void) {
  struct sigaction old;
  CHECK(handle_with(SIGSEGV, back_to_caller, 0, &old) == 0);
  // Memory that is written and run, then written again.
  unsigned* code = mmap(NULL, 65536, PROT_READ | PROT_WRITE | PROT_EXEC, MAP_PRIVATE_ANONYMOUS, -1, 0);
  CHECK(code != (unsigned*)-1);
  long (*volatile run)(void) = (long (*)(void))code;
  for (unsigned i = 1; i < 50; ++i) {
    write_code(code, i);
    write_code(code + 16 * i, i + 1000);
    clear_cache(code), clear_cache(code + 16 * i);
    CHECK(run() == i && ((long (*)(void))(code + 16 * i))() == i + 1000);
  }
  // A comparator the C library calls: cmp w, w of what the pointers show, descending.
  static const unsigned descending[] = {0xb9400002u /* ldr w2, [x0] */, 0xb9400023u /* ldr w3, [x1] */,
                                        0x4b020060u /* sub w0, w3, w2 */, 0xd65f03c0u /* ret */};
  for (int i = 0; i < 4; ++i) code[8000 + i] = descending[i];
  clear_cache(code + 8000);
  int items[5] = {4, 9, 1, 7, 3};
  qsort(items, 5, 4, (int (*)(const void*, const void*))(void*)(code + 8000));
  CHECK(items[0] == 9 && items[1] == 7 && items[2] == 4 && items[3] == 3 && items[4] == 1);
  // Not executable while it is written (W^X); then again. (What has run once may go on running from the translator's
  // cache; `fresh` never has.)
  for (unsigned i = 0; i < 10; ++i) {
    unsigned* const fresh = code + 1000 + 16 * i;
    CHECK(mprotect(code, 65536, PROT_READ | PROT_WRITE) == 0);
    write_code(code, i + 100);
    write_code(fresh, i + 200);
    clear_cache(code), clear_cache(fresh);
    g_count = 0;
    CHECK(((long (*)(void))fresh)() == 1234 && g_count == 1 && g_sig == SIGSEGV && g_code == SEGV_ACCERR && g_address == fresh);
    CHECK(mprotect(code, 65536, PROT_READ | PROT_EXEC) == 0);
    CHECK(run() == i + 100 && ((long (*)(void))fresh)() == i + 200 && g_count == 1);
  }
  CHECK(handle_with(SIGSEGV, skip, 0, NULL) == 0);
  __asm__ volatile("str wzr, [%0]" : : "r"(code) : "x11", "memory");
  CHECK(g_count == 1 && g_code == SEGV_ACCERR && g_address == code && run() == 109);
  CHECK(handle_with(SIGSEGV, back_to_caller, 0, NULL) == 0);
  // Pages replaced, then unmapped.
  CHECK(mprotect(code, 65536, PROT_READ | PROT_WRITE | PROT_EXEC) == 0 && run() == 109);
  CHECK(mmap(code, 16384, PROT_READ | PROT_WRITE, MAP_PRIVATE_ANONYMOUS | MAP_FIXED, -1, 0) == code);
  CHECK(run() == 1234 && g_count == 1 && g_code == SEGV_ACCERR);
  write_code(code + 8000, 5);
  clear_cache(code + 8000);
  CHECK(((long (*)(void))(code + 8000))() == 5 && munmap(code, 65536) == 0);
  g_count = 0;
  CHECK(((long (*)(void))(code + 8000))() == 1234 && g_count == 1 && g_code == SEGV_MAPERR);
  // One memory seen twice: written through one view, run through the other.
  const int fd = memfd_create("code", 0);
  CHECK(fd >= 0 && ftruncate(fd, 16384) == 0);
  unsigned* writable = mmap(NULL, 16384, PROT_READ | PROT_WRITE, MAP_SHARED, fd, 0);
  unsigned* runnable = mmap(NULL, 16384, PROT_READ | PROT_EXEC, MAP_SHARED, fd, 0);
  CHECK(writable != (unsigned*)-1 && runnable != (unsigned*)-1 && writable != runnable);
  for (unsigned i = 1; i < 10; ++i) {
    write_code(writable, i);
    clear_cache(runnable);
    CHECK(((long (*)(void))runnable)() == i);
  }
  CHECK(munmap(writable, 16384) == 0 && ((long (*)(void))runnable)() == 9 && munmap(runnable, 16384) == 0 && close(fd) == 0);
  return sigaction(SIGSEGV, &old, NULL) ? __LINE__ : 0;
}

// Atomic instructions where there is nothing, and a pair that is not aligned.
#define SKIPPED(text, at, sig, code)                                                                              \
  do {                                                                                                            \
    g_count = 0;                                                                                                  \
    __asm__ volatile(".arch armv8.1-a\n mov x0, #1\n mov x1, #1\n mov x2, #1\n mov x3, #1\n" text                  \
                     : : "r"(at) : "x0", "x1", "x2", "x3", "x11", "cc", "memory");                                  \
    CHECK(g_count == 1 && g_sig == sig && g_code == code && g_address == (void*)(at) && g_context.regs[0] == 1);   \
  } while (0)
int atomic_faults(void) {
  struct sigaction segv, bus;
  CHECK(handle_with(SIGSEGV, skip, 0, &segv) == 0 && handle_with(SIGBUS, skip, 0, &bus) == 0);
  for (int round = 0; round < 10; ++round) {
    const unsigned long at = 0x2000;
    SKIPPED("ldadd x0, x1, [%0]", at, SIGSEGV, SEGV_MAPERR);
    SKIPPED("swpalb w0, w1, [%0]", at, SIGSEGV, SEGV_MAPERR);
    SKIPPED("cas x0, x1, [%0]", at, SIGSEGV, SEGV_MAPERR);
    SKIPPED("casp x0, x1, x2, x3, [%0]", at, SIGSEGV, SEGV_MAPERR);
    SKIPPED("casp w0, w1, w2, w3, [%0]", at, SIGSEGV, SEGV_MAPERR);
    SKIPPED("ldxr x1, [%0]", at, SIGSEGV, SEGV_MAPERR);
    SKIPPED("ldaxp x1, x2, [%0]", at, SIGSEGV, SEGV_MAPERR);
    static long words[4] __attribute__((aligned(16))) = {1, 1, 1, 1};
    const unsigned long odd = (unsigned long)words + 8;
    SKIPPED("casp x0, x1, x2, x3, [%0]", odd, SIGBUS, 1);  // BUS_ADRALN
    // The code goes on with working atomics.
    CHECK(__atomic_add_fetch(&words[0], 1, __ATOMIC_SEQ_CST) == 2 && __atomic_sub_fetch(&words[0], 1, __ATOMIC_SEQ_CST) == 1);
  }
  return sigaction(SIGSEGV, &segv, NULL) || sigaction(SIGBUS, &bus, NULL) ? __LINE__ : 0;
}

// The top byte of an address is ignored (TBI), and is not in si_addr.
int tagged_addresses(void) {
  static long words[4] __attribute__((aligned(16))) = {1, 2, 3, 4};
  long* volatile tagged = (long*)((unsigned long)words | 0xb4ul << 56);
  CHECK(tagged[0] == 1 && tagged[3] == 4);
  tagged[1] = 20;
  CHECK(words[1] == 20 && *(volatile int*)&tagged[1] == 20 && *(volatile char*)&tagged[1] == 20);
  CHECK(__atomic_add_fetch(&tagged[2], 1, __ATOMIC_SEQ_CST) == 4 && words[2] == 4);
  long before;
  __asm__ volatile(".arch armv8.1-a\n ldadd %1, %0, [%2]" : "=&r"(before) : "r"(5l), "r"(&tagged[2]) : "memory");
  CHECK(before == 4 && words[2] == 9);
  __asm__ volatile("ldr q0, [%0]\n str q0, [%1]" : : "r"(tagged), "r"(tagged + 2) : "v0", "memory");
  CHECK(words[2] == 1 && words[3] == 20);
  words[0] = 1, words[1] = 2, words[2] = 3, words[3] = 4;
  struct sigaction old;
  CHECK(handle_with(SIGSEGV, skip, 0, &old) == 0);
  __asm__ volatile("ldr x11, [%0]" : : "r"(0x1200ul | 0xb4ul << 56) : "x11");
  CHECK(g_count == 1 && g_address == (void*)0x1200);
  return sigaction(SIGSEGV, &old, NULL) ? __LINE__ : 0;
}

// A stack that overflows: the handler runs on sigaltstack's.
static char g_other_stack[32768] __attribute__((aligned(16)));
static volatile int g_on_other, g_refused;
static void overflowed(int sig, struct siginfo* info, struct ucontext* u) {
  char here;
  remember(sig, info, u);
  g_on_other = &here > g_other_stack && &here < g_other_stack + sizeof g_other_stack;
  struct stack now, other = {g_other_stack, 0, sizeof g_other_stack};
  g_refused = sigaltstack(NULL, &now) == 0 && now.flags == 1 && now.sp == g_other_stack && sigaltstack(&other, NULL) == -1 && *__errno() == EPERM;
  siglongjmp(g_out, 1);
}
static int by_value(const void* a, const void* b) { return *(const int*)a - *(const int*)b; }
__attribute__((noinline)) static int without_end(int n) {
  if (n < 0) return n;
  volatile char room[2000];
  room[n % 2000] = (char)n;
  return without_end(n + 1) + room[n % 1999];
}
static int without_end_in_callback(const void* a, const void* b) { return without_end(1) + by_value(a, b); }
static void* overflow(void* unused) {
  (void)unused;
  struct stack before, other = {g_other_stack, 0, sizeof g_other_stack};
  if (sigaltstack(&other, &before) || before.flags != 2) return (void*)(long)__LINE__;
  for (int round = 0; round < 4; ++round) {
    g_on_other = g_refused = 0;
    if (!sigsetjmp(g_out, 1)) {
      int items[4] = {3, 1, 2, 0};
      if (round % 2) qsort(items, 4, 4, without_end_in_callback);
      without_end(round);
      return (void*)(long)__LINE__;
    }
    struct attributes a;
    if (!g_on_other || !g_refused || g_sig != SIGSEGV || g_code != SEGV_ACCERR || pthread_getattr_np(pthread_self(), &a)) return (void*)(long)__LINE__;
    // Below the stack, which is that of the code that overflowed.
    if ((char*)g_address >= (char*)a.stack_base || (char*)g_address < (char*)a.stack_base - 65536) return (void*)(long)__LINE__;
    if ((char*)&a < (char*)a.stack_base || (char*)&a >= (char*)a.stack_base + a.stack_size) return (void*)(long)__LINE__;
  }
  struct stack none = {NULL, 2, 0}, now;
  if (sigaltstack(&none, &now) || now.flags != 0 || now.size != sizeof g_other_stack) return (void*)(long)__LINE__;
  return NULL;
}
int overflowed_stacks(void) {
  struct sigaction old;
  CHECK(handle_with(SIGSEGV, overflowed, SA_ONSTACK, &old) == 0);
  long failed = (long)overflow(NULL);
  if (failed) return (int)failed;
  long thread;
  CHECK(pthread_create(&thread, NULL, overflow, NULL) == 0 && pthread_join(thread, (void**)&failed) == 0);
  if (failed) return (int)failed;
  return sigaction(SIGSEGV, &old, NULL) ? __LINE__ : 0;
}

// Faults in a handler and in the callback of a host function.
static long g_loaded;
static void faults_too(int sig, struct siginfo* info, struct ucontext* u) {
  (void)sig, (void)info;
  __asm__ volatile("mov x11, #1\n ldr x11, [%0]\n str x11, [%1]" : : "r"(0x3000l), "r"(&g_loaded) : "x11", "memory");
  u->mask |= bit(SIGUSR2);
}
static int g_compared;
static int comparing(const void* a, const void* b) {
  ++g_compared;
  if (g_compared == 2) __asm__ volatile("ldr x11, [%0]" : : "r"(0x3008l) : "x11");
  if (g_compared == 4) *(volatile int*)0x3010 = 1;
  return by_value(a, b);
}
int nested_faults(void) {
  struct sigaction segv, usr1;
  CHECK(handle_with(SIGSEGV, skip, 0, &segv) == 0 && handle_with(SIGUSR1, faults_too, 0, &usr1) == 0);
  CHECK(raise(SIGUSR1) == 0 && g_count == 1 && g_address == (void*)0x3000 && g_loaded == 77);
  unsigned long mask = 0;  // the one its frame was left with
  CHECK(sigprocmask(0, NULL, &mask) == 0 && (mask & bit(SIGUSR2)) && !(mask & bit(SIGUSR1)) && !(mask & bit(SIGSEGV)));
  mask = bit(SIGUSR2);
  CHECK(sigprocmask(1, &mask, NULL) == 0);
  int items[8] = {5, 3, 8, 1, 9, 2, 7, 4};
  g_count = g_compared = 0;
  if (!sigsetjmp(g_out, 1)) {
    struct sigaction act = {SA_SIGINFO, leave, 0, NULL};
    g_compared = 3;  // the first comparison writes
    CHECK(sigaction(SIGSEGV, &act, NULL) == 0);
    qsort(items, 8, 4, comparing);
    return __LINE__;
  }
  CHECK(g_count == 1 && g_address == (void*)0x3010);
  CHECK(handle_with(SIGSEGV, skip, 0, NULL) == 0);
  g_compared = 0;
  // The second comparison reads, the handler goes on, and the sort ends.
  int few[3] = {3, 2, 1};
  qsort(few, 3, 4, comparing);
  CHECK(g_count == 1 && few[0] == 1 && few[2] == 3);
  return sigaction(SIGSEGV, &segv, NULL) || sigaction(SIGUSR1, &usr1, NULL) ? __LINE__ : 0;
}

// A thread that computes without calling anything is stopped by a signal, its registers on its stack, and goes on
// where it was: how the garbage collectors of the C heap (Boehm's) stop the world.
static int g_stopped[4];
static volatile int g_restart, g_done;
static struct ucontext* volatile g_frame;
static void* volatile g_inside;
static void suspend(int sig, struct siginfo* info, struct ucontext* u) {
  char here;
  remember(sig, info, u);
  g_frame = u;
  g_inside = &here;
  sem_post(g_stopped);
  const unsigned long all = ~bit(SIGXCPU);
  while (!g_restart) sigsuspend(&all);
  g_restart = 0;
  g_frame = NULL;
  sem_post(g_stopped);
}
static void restart(int sig, struct siginfo* info, struct ucontext* u) { (void)sig, (void)info, (void)u; g_restart = 1; }
struct computing { struct attributes stack; long turns, wrong; };
static void* compute(void* out) {
  struct computing* c = out;
  if (pthread_getattr_np(pthread_self(), &c->stack)) return (void*)(long)__LINE__;
  sem_post(g_stopped);
  // X19 to X22 hold what nothing else does; the sum says whether a turn was lost or done twice.
  long turns, wrong;
  __asm__ volatile(
      "movz x19, #0x1919\n movk x19, #0xbeef, lsl #16\n mov x20, #0\n mov x21, #0\n mov x22, #0\n"
      "sub sp, sp, #64\n str x19, [sp, #8]\n"
      "1: add x20, x20, #1\n add x21, x21, x20\n sub x21, x21, x20\n add x22, x22, #1\n"
      "ldr x9, [sp, #8]\n cmp x9, x19\n cinc x21, x21, ne\n"
      "ldr w9, [%[done]]\n cbz w9, 1b\n"
      "add sp, sp, #64\n sub %[wrong], x20, x22\n orr %[wrong], %[wrong], x21\n mov %[turns], x20\n"
      : [turns] "=&r"(turns), [wrong] "=&r"(wrong)
      : [done] "r"(&g_done)
      : "x9", "x19", "x20", "x21", "x22", "cc", "memory");
  c->turns = turns;
  c->wrong = wrong;
  return NULL;
}
int stopped_threads(void) {
  struct sigaction pwr, xcpu, stop = {SA_SIGINFO, suspend, 0, NULL};
  stop.mask = bit(SIGXCPU);
  CHECK(sem_init(g_stopped, 0, 0) == 0 && sigaction(SIGPWR, &stop, &pwr) == 0 && handle_with(SIGXCPU, restart, 0, &xcpu) == 0);
  g_done = g_restart = 0;
  long thread, failed = 0;
  struct computing c = {0};
  CHECK(pthread_create(&thread, NULL, compute, &c) == 0 && sem_wait(g_stopped) == 0);
  unsigned long last = 0;
  for (int i = 0; i < 200; ++i) {
    if (i % 50 == 0) usleep(2000);
    CHECK(pthread_kill(thread, SIGPWR) == 0 && sem_wait(g_stopped) == 0);
    const struct ucontext* u = g_frame;
    const char* const low = c.stack.stack_base;
    const char* const high = low + c.stack.stack_size;
    // The handler's frame and the registers are on the stack the thread says is its own, below the stack pointer.
    CHECK((char*)u > low && (const char*)(u + 1) <= (const char*)u->sp && (const char*)u->sp < high && (char*)g_inside > low && (char*)g_inside < (char*)u);
    if (i) CHECK(u->regs[19] == 0xbeef1919ul && u->regs[20] >= last && u->regs[20] - u->regs[22] <= 1);
    if (i) last = u->regs[20];
    CHECK(pthread_kill(thread, SIGXCPU) == 0 && sem_wait(g_stopped) == 0);
  }
  g_done = 1;
  CHECK(pthread_join(thread, (void**)&failed) == 0 && !failed && c.turns >= (long)last && last > 0 && c.wrong == 0);
  return sigaction(SIGPWR, &pwr, NULL) || sigaction(SIGXCPU, &xcpu, NULL) ? __LINE__ : 0;
}
