// AArch64 code called back by the host (runtime/arm64, ADR-013, A3): qsort's comparator (a guest
// function the host calls as System V code), nested calls guest -> host -> guest -> host, a
// pthread_create routine on a new thread, __thread variables through R_AARCH64_TLSDESC, and the
// stack protector's guard read at [TPIDR_EL0 + 40] (built with -fstack-protector-all, API 29: ELF TLS).
typedef unsigned long size_t;
typedef long pthread_t;

void qsort(void* base, size_t n, size_t size, int (*cmp)(const void*, const void*));
int snprintf(char* out, size_t n, const char* fmt, ...);
int strcmp(const char* a, const char* b);
int pthread_create(pthread_t* t, const void* attr, void* (*start)(void*), void* arg);
int pthread_join(pthread_t t, void** result);

static int numeric(const void* a, const void* b) {
  long x = *(const long*)a, y = *(const long*)b;
  return (x > y) - (x < y);
}

// Nested: the comparator itself calls the host.
static int textual(const void* a, const void* b) {
  char x[24], y[24];
  snprintf(x, sizeof x, "%ld", *(const long*)a);
  snprintf(y, sizeof y, "%ld", *(const long*)b);
  return strcmp(x, y);
}

void sort_numbers(long* v, long n) { qsort(v, (size_t)n, sizeof(long), numeric); }
void sort_text(long* v, long n) { qsort(v, (size_t)n, sizeof(long), textual); }

static __thread long counter;
__thread long shared_value = 7;

long bump(long by) {
  counter += by;
  return counter;
}

static void* worker(void* arg) {
  for (int i = 0; i < 5; ++i) bump(1);
  *(long*)arg = shared_value;  // initialized from the template on this thread
  shared_value = 1000;
  return (void*)(counter * 10);
}

// The worker's thread has its own blocks: 5 * 10 returned, 7 seen, this thread's unchanged.
long threads(void) {
  pthread_t t;
  long seen = 0;
  void* result = 0;
  if (pthread_create(&t, 0, worker, &seen) != 0) return -1;
  if (pthread_join(t, &result) != 0) return -2;
  return (long)result * 1000 + seen * 100 + shared_value;
}

// A frame with a buffer: the guard is read twice at [TPIDR_EL0 + 40].
long guarded(const char* s) {
  char buf[64];
  long n = 0;
  while (s[n] && n < 63) {
    buf[n] = s[n];
    ++n;
  }
  buf[n] = 0;
  long h = 0;
  for (long i = 0; i < n; ++i) h = h * 31 + buf[i];
  return h;
}
