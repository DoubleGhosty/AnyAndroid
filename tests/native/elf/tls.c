// ELF TLS (PT_TLS, -fno-emulated-tls as from API 29: the general-dynamic model through
// __tls_get_addr) and bionic's %fs slots, read by -fstack-protector-all in every function and
// directly as bionic's __get_tls does (test_elf_tls.cpp).
__thread int per_thread = 3;
static __thread char text[16] = "initial";  // .tdata
static __thread long zeroed[4];             // .tbss

int get_per_thread(void) { return per_thread; }
int bump(int by) { return per_thread += by; }
const char* tls_text(void) { return text; }
long* tls_zeroed(void) { return zeroed; }

// The slots: %fs:0 (SELF), %fs:0x28 (the stack guard), the latter also by moffs (A1).
void* tls_self(void) {
  void* p;
  __asm__ volatile("mov %%fs:0, %0" : "=r"(p));
  return p;
}
unsigned long tls_guard(void) {
  unsigned long g;
  __asm__ volatile("mov %%fs:0x28, %0" : "=r"(g));
  return g;
}
unsigned long tls_guard_moffs(void) {
  unsigned long g;
  __asm__ volatile("movabs %%fs:0x28, %%rax" : "=a"(g));
  return g;
}

// A local array: the prologue stores %fs:0x28 below it, the epilogue compares.
int protected_sum(const char* s) {
  char local[32];
  int n = 0;
  for (; s[n] && n < 31; ++n) local[n] = s[n];
  local[n] = 0;
  int sum = 0;
  for (int i = 0; local[i]; ++i) sum += local[i];
  return sum;
}
