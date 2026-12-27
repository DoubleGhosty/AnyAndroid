// Functions chosen when the library is loaded (STT_GNU_IFUNC), for x86_64 (test_elf.cpp) and arm64 (test_arm64.cpp):
// the resolver runs among the relocations, from code that must already be executable, and reads data relocated
// before. bionic gives it AT_HWCAP and a table on arm64, nothing on x86_64.

typedef int (*op)(int);

static int twice(int v) { return 2 * v; }
static int thrice(int v) { return 3 * v; }
static int g_factor = 3;
static int* volatile g_which = &g_factor;  // a relative relocation: they come first

int g_resolved = 0;

#ifdef __aarch64__
struct ifunc_arg {  // __ifunc_arg_t
  unsigned long size, hwcap, hwcap2, hwcap3, hwcap4;
};
static op choose(unsigned long hwcap, const struct ifunc_arg* arg) {
  const unsigned long has_table = 1ul << 62;  // _IFUNC_ARG_HWCAP
  ++g_resolved;
  if (!(hwcap & has_table) || arg->size != sizeof *arg || arg->hwcap != (hwcap & ~has_table) || !(arg->hwcap & 2 /* ASIMD */)) return twice;
  return *g_which == 3 ? thrice : twice;
}
#else
static op choose(void) {
  ++g_resolved;
  return *g_which == 3 ? thrice : twice;
}
#endif

int chosen(int v) __attribute__((ifunc("choose")));         // R_*_JUMP_SLOT and GLOB_DAT to an STT_GNU_IFUNC
static int inside(int v) __attribute__((ifunc("choose")));  // R_*_IRELATIVE

op g_table[2] = {chosen, inside};

int resolved(void) { return g_resolved; }
int call_chosen(int v) { return chosen(v); }
int call_inside(int v) { return inside(v); }
int call_table(int v) { return g_table[0](v) * 1000 + g_table[1](v); }
