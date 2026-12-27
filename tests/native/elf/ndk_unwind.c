// The unwinder of libc (unwind.cpp): stack traces, exceptions in two phases, forced unwinding, frames described by
// the application. Compiled with -fexceptions: a variable with a cleanup function has a landing pad, that the
// personality routine below finds in clang's tables (it stands for a C++ library's). Each function returns 0, or
// the line of the first check that failed.
#pragma clang attribute push(__attribute__((noinline)), apply_to = function)
#include <stddef.h>
#include <stdint.h>

#define CHECK(c) do { if (!(c)) return __LINE__; } while (0)
enum { NO_REASON = 0, FOREIGN = 1, NORMAL_STOP = 4, END_OF_STACK = 5, HANDLER_FOUND = 6, INSTALL_CONTEXT = 7, CONTINUE_UNWIND = 8 };
enum { SEARCH = 1, CLEANUP = 2, HANDLER_FRAME = 4, FORCE = 8, AT_END = 16 };

struct context;
struct exception { uint64_t type; void (*cleanup)(int, struct exception*); uint64_t private_1, private_2; } __attribute__((aligned(16)));
struct info { const char* file; void* base; const char* name; void* address; };
struct bases { void *text, *data, *function; };
extern int _Unwind_RaiseException(struct exception*), _Unwind_Resume_or_Rethrow(struct exception*);
extern int _Unwind_ForcedUnwind(struct exception*, int (*)(int, int, uint64_t, struct exception*, struct context*, void*), void*);
extern int _Unwind_Backtrace(int (*)(struct context*, void*), void*);
extern void _Unwind_DeleteException(struct exception*), _Unwind_SetGR(struct context*, int, uint64_t), _Unwind_SetIP(struct context*, uint64_t);
extern uint64_t _Unwind_GetGR(struct context*, int), _Unwind_GetIP(struct context*), _Unwind_GetIPInfo(struct context*, int*), _Unwind_GetCFA(struct context*);
extern uint64_t _Unwind_GetLanguageSpecificData(struct context*), _Unwind_GetRegionStart(struct context*);
extern void *_Unwind_FindEnclosingFunction(void*), *_Unwind_Find_FDE(void*, struct bases*);
extern void __register_frame(void*), __deregister_frame(void*);
extern int backtrace(void**, int), dladdr(const void*, struct info*), strcmp(const char*, const char*), pipe(int*), close(int);
extern char **backtrace_symbols(void* const*, int), *strstr(const char*, const char*);
extern void backtrace_symbols_fd(void* const*, int, int), free(void*), qsort(void*, size_t, size_t, int (*)(const void*, const void*));
extern long read(int, void*, size_t);
extern void *mmap(void*, size_t, int, int, int, long), *memcpy(void*, const void*, size_t);
extern int munmap(void*, size_t);
extern int setjmp(long*);
extern void longjmp(long*, int) __attribute__((noreturn));

// --- stack traces ---

static void* g_trace[32];
static int g_traced, g_room;
void trace_c(void) {
  g_traced = backtrace(g_trace, g_room);
  __asm__ volatile("");
}
// A frame pointer, and a size only known when it runs.
int trace_b(int n) {
  volatile char room[n];
  room[n - 1] = 3;
  trace_c();
  return room[n - 1];
}
int trace_a(int n) { return trace_b(n) + 1; }
static int same_name(void* address, const char* name) {
  struct info info = {0};
  return dladdr(address, &info) && info.name && !strcmp(info.name, name) && (char*)info.address < (char*)address;
}
int stack_traces(void) {
  g_room = 32;
  CHECK(trace_a(100) == 4 && g_traced >= 5);
  CHECK(same_name(g_trace[1], "trace_c") && same_name(g_trace[2], "trace_b") && same_name(g_trace[3], "trace_a") && same_name(g_trace[4], "stack_traces"));
  const int whole = g_traced;
  g_room = 3;
  CHECK(trace_a(5000) == 4 && g_traced == 3 && same_name(g_trace[2], "trace_b"));
  CHECK(backtrace(g_trace, 0) == 0 && backtrace(g_trace, -1) == 0);
  g_room = 32;
  CHECK(trace_a(1) == 4 && g_traced == whole);
  char** lines = backtrace_symbols(g_trace, g_traced);
  CHECK(lines && strstr(lines[1], "ndk_unwind") && strstr(lines[1], "(trace_c+0x") && strstr(lines[1], ") [0x") && strstr(lines[3], "(trace_a+0x"));
  free(lines);
  CHECK(!backtrace_symbols(g_trace, 0));
  int fds[2];
  char text[256] = {0};
  CHECK(pipe(fds) == 0);
  backtrace_symbols_fd(g_trace + 3, 1, fds[1]);
  const long n = read(fds[0], text, 255);
  CHECK(n > 0 && text[n - 1] == '\n' && strstr(text, "(trace_a+0x") && close(fds[0]) == 0 && close(fds[1]) == 0);
  return 0;
}

struct walk { int frames, stop_at; uint64_t frame, start; };
static int walk_one(struct context* c, void* arg) {
  struct walk* w = arg;
  int before = 7;
  if (_Unwind_GetIPInfo(c, &before) != _Unwind_GetIP(c) || before) return 9;
  if (w->frames && _Unwind_GetCFA(c) <= w->frame) return 9;  // the stack goes down
  w->frame = _Unwind_GetCFA(c);
  if (!w->frames++) w->start = _Unwind_GetRegionStart(c);
  return w->frames == w->stop_at ? NORMAL_STOP : NO_REASON;
}
int walk_from(struct walk* w) {
  const int r = _Unwind_Backtrace(walk_one, w);
  __asm__ volatile("");  // not a tail call
  return r;
}
int walks(void) {
  struct walk w = {0}, two = {.stop_at = 2};
  CHECK(walk_from(&w) == END_OF_STACK && w.frames >= 2 && w.start == (uint64_t)walk_from);
  CHECK(walk_from(&two) == NORMAL_STOP && two.frames == 2);
  struct bases bases = {(void*)1, (void*)1, (void*)1};
  CHECK(_Unwind_FindEnclosingFunction((char*)walk_from + 1) == (void*)walk_from);
  CHECK(_Unwind_Find_FDE((char*)trace_a + 1, &bases) && bases.function == (void*)trace_a && !bases.data);
  CHECK(!_Unwind_FindEnclosingFunction(&w) && !_Unwind_Find_FDE(&w, &bases) && !bases.function);
  return 0;
}
// Through a function of libc: the trace ends or goes on, the comparisons too.
static int compare(const void* a, const void* b) {
  if (g_traced < 0) g_traced = backtrace(g_trace, 32);
  return *(const int*)a - *(const int*)b;
}
int callbacks(void) {
  int numbers[] = {4, 2, 9, 1};
  g_traced = -1;
  qsort(numbers, 4, sizeof(int), compare);
  CHECK(g_traced >= 2 && numbers[0] == 1 && numbers[1] == 2 && numbers[2] == 4 && numbers[3] == 9);
  return 0;
}

// --- exceptions ---

static uint64_t uleb(const uint8_t** p) {
  uint64_t v = 0;
  for (int shift = 0;; shift += 7) {
    const uint8_t b = *(*p)++;
    v |= (uint64_t)(b & 0x7f) << shift;
    if (!(b & 0x80)) return v;
  }
}
static uint64_t encoded(const uint8_t** p, uint8_t encoding) {
  if ((encoding & 0x0f) == 1) return uleb(p);
  uint32_t v;
  memcpy(&v, *p, 4);
  *p += 4;
  return v;
}
static uint64_t g_catcher;  // the function that catches
static int g_searches, g_handler_frames, g_foreign;
int __gcc_personality_v0(int version, int actions, uint64_t type, struct exception* e, struct context* c) {
  const uint8_t* p = (const uint8_t*)_Unwind_GetLanguageSpecificData(c);
  if (version != 1 || type != e->type) return 3;
  if (!p) return CONTINUE_UNWIND;
  const uint64_t start = _Unwind_GetRegionStart(c), at = _Unwind_GetIP(c) - 1 - start;
  if (*p++ != 0xff) return 3;             // the landing pads are counted from the function's start
  if (*p++ != 0xff) uleb(&p);             // the types
  const uint8_t encoding = *p++;
  const uint64_t length = uleb(&p);
  for (const uint8_t* end = p + length; p < end;) {
    const uint64_t begin = encoded(&p, encoding), size = encoded(&p, encoding), pad = encoded(&p, encoding);
    uleb(&p);
    if (at < begin || at >= begin + size) continue;
    if (!pad) return CONTINUE_UNWIND;
    if (actions & SEARCH) {
      g_searches++;
      return start == g_catcher ? HANDLER_FOUND : CONTINUE_UNWIND;
    }
    if (actions & HANDLER_FRAME) g_handler_frames++;
    _Unwind_SetGR(c, 0, (uint64_t)e);
    _Unwind_SetGR(c, 1, 0);
    _Unwind_SetIP(c, start + pad);
    return INSTALL_CONTEXT;
  }
  return CONTINUE_UNWIND;
}

static long g_order[8], g_sum, g_caught[64];
static int g_cleaned;
static void note(long* v) { g_order[g_cleaned++ & 7] = *v; }
static inline __attribute__((always_inline)) void add(long* v) { g_sum += *v; }  // a register's value in the landing pad
static void caught(long* v) {
  g_order[g_cleaned++ & 7] = *v;
  if (*v == 77) longjmp(g_caught, 1);
}
static struct exception g_exception = {.type = 0x414e4459414e4400};
static int g_result;
void thrower(volatile long* seed) {
  long a = seed[0], b = seed[1], c = seed[2], d = seed[3];
  g_result = _Unwind_RaiseException(&g_exception);
  g_order[7] = a + b + c + d;
}
void middle(volatile long* seed, int n) {
  long mark __attribute__((cleanup(note))) = seed[0] + 10;
  long kept __attribute__((cleanup(add))) = seed[1] * 1000;
  volatile char room[n];
  room[0] = 1;
  thrower(seed);
  room[n - 1] = 2;
}
void without_cleanup(volatile long* seed) {
  long a = seed[2], b = seed[3];
  middle(seed, 33);
  g_order[6] = a * b;
}
void catcher(volatile long* seed) {
  long last __attribute__((cleanup(caught))) = 77;
  long kept __attribute__((cleanup(add))) = seed[3] * 100000;
  without_cleanup(seed);
}
static void deleted(int reason, struct exception* e) { g_foreign = reason + (e == &g_exception ? 100 : 0); }
int exceptions(void) {
  volatile long seed[] = {1, 2, 3, 4};
  // Nobody catches it: it comes back, nothing was cleaned up on its way.
  g_searches = 0;
  thrower(seed);
  CHECK(g_result == END_OF_STACK && g_cleaned == 0 && g_order[7] == 10);
  middle(seed, 9);  // the cleanups of a normal return
  CHECK(g_result == END_OF_STACK && g_searches == 1 && g_cleaned == 1 && g_order[0] == 11 && g_sum == 2000);
  g_catcher = (uint64_t)catcher;
  for (int i = 1; i <= 3; ++i) {
    g_cleaned = g_handler_frames = g_searches = 0;
    g_sum = 0;
    g_order[6] = 0;
    if (!setjmp(g_caught)) {
      catcher(seed);
      return __LINE__;
    }
    CHECK(g_searches == 2 && g_handler_frames == 1 && g_cleaned == 2 && g_order[0] == 11 && g_order[1] == 77 && g_order[6] == 0);
    CHECK(g_sum == 402000);
  }
  g_exception.cleanup = deleted;
  _Unwind_DeleteException(&g_exception);
  CHECK(g_foreign == FOREIGN + 100);
  g_exception.cleanup = NULL;
  _Unwind_DeleteException(&g_exception);
  return 0;
}

// _Unwind_Resume_or_Rethrow of a caught exception: a new search.
void rethrower(void) { g_result = _Unwind_Resume_or_Rethrow(&g_exception); __asm__ volatile(""); }
void catcher_of_rethrown(void) {
  long last __attribute__((cleanup(caught))) = 77;
  rethrower();
}
int rethrown(void) {
  g_exception.private_1 = 0;
  g_catcher = (uint64_t)catcher_of_rethrown;
  g_cleaned = 0;
  if (!setjmp(g_caught)) {
    catcher_of_rethrown();
    return __LINE__;
  }
  CHECK(g_cleaned == 1);
  g_catcher = 0;
  rethrower();
  CHECK(g_result == END_OF_STACK);
  return 0;
}

// Forced: every cleanup runs, without a search, until the stop function has enough.
static int g_stops, g_last;
static int stop(int version, int actions, uint64_t type, struct exception* e, struct context* c, void* arg) {
  if (version != 1 || type != e->type || !(actions & FORCE) || !(actions & CLEANUP)) return 9;
  g_stops++;
  g_last = actions;
  if (arg && _Unwind_GetRegionStart(c) == (uint64_t)arg) longjmp(g_caught, 2);
  return NO_REASON;
}
static void* g_target;
void forcer(void) { g_result = _Unwind_ForcedUnwind(&g_exception, stop, g_target); __asm__ volatile(""); }
void forced_middle(long v) {
  long mark __attribute__((cleanup(note))) = v;
  long other __attribute__((cleanup(note))) = v + 1;
  forcer();
}
void forced_target(void) {
  forced_middle(5);
  g_result = -1;
}
int forced(void) {
  g_cleaned = g_searches = g_stops = 0;
  g_target = forced_target;
  const int r = setjmp(g_caught);
  if (!r) {
    forced_target();
    return __LINE__;
  }
  CHECK(r == 2 && g_cleaned == 2 && g_order[0] == 6 && g_order[1] == 5 && g_searches == 0 && g_stops >= 3);
  g_target = NULL;
  g_stops = 0;
  forcer();  // no cleanup on this stack: to its end
  CHECK(g_result == 2 && g_last == (FORCE | CLEANUP | AT_END) && g_stops >= 3);
  g_exception.private_1 = 0;
  return 0;
}

// --- code of the application's own ---

// A function written at run time, that calls the one it is given, and its description by __register_frame.
static const uint8_t kCode[] = {
#ifdef __x86_64__
    0x48, 0x83, 0xec, 0x18, 0xff, 0xd7, 0x48, 0x83, 0xc4, 0x18, 0xc3, 0x90,  // sub $24, %rsp; call *%rdi; add $24, %rsp; ret
#else
    0xfd, 0x7b, 0xbf, 0xa9, 0x00, 0x00, 0x3f, 0xd6, 0xfd, 0x7b, 0xc1, 0xa8, 0xc0, 0x03, 0x5f, 0xd6,  // stp x29, x30, [sp, #-16]!; blr x0; ldp x29, x30, [sp], #16; ret
#endif
};
static const uint8_t kFrames[] = {
    // CIE: 16 bytes after the length, version 1, no augmentation, factors 1 and -8, the return address's register
#ifdef __x86_64__
    16, 0, 0, 0, 0, 0, 0, 0, 1, 0, 1, 0x78, 16, 0x0c, 7, 8, 0x90, 1, 0, 0,
#else
    16, 0, 0, 0, 0, 0, 0, 0, 1, 0, 1, 0x78, 30, 0x0c, 31, 0, 0, 0, 0, 0,
#endif
    // FDE: the CIE 24 bytes before, the start (written below), the size
    28, 0, 0, 0, 24, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, sizeof kCode, 0, 0, 0, 0, 0, 0, 0,
#ifdef __x86_64__
    0x44, 0x0e, 32, 0x46, 0x0e, 8, 0, 0,  // after 4: CFA rsp+32; after 6 more: rsp+8
#else
    0x44, 0x0e, 16, 0x9e, 1, 0x9d, 2, 0,  // after 4: CFA sp+16, x30 at -8, x29 at -16
#endif
    0, 0, 0, 0};
void through(void (*code)(void (*)(void))) { code(trace_c); __asm__ volatile(""); }
int described_code(void) {
  uint8_t frames[sizeof kFrames] __attribute__((aligned(8)));
#ifdef __x86_64__
  const int protection = 7;  // readable, writable, executable
#else
  const int protection = 3;  // the translator reads it
#endif
  uint8_t* code = mmap(NULL, 4096, protection, 0x22, -1, 0);
  CHECK(code != (uint8_t*)-1);
  memcpy(code, kCode, sizeof kCode);
  memcpy(frames, kFrames, sizeof kFrames);
  memcpy(frames + 28, &code, 8);
  g_room = 32;
  through((void (*)(void (*)(void)))(uintptr_t)code);
  CHECK(g_traced <= 3);  // the unknown code ends the trace
  __register_frame(frames + 20);
  through((void (*)(void (*)(void)))(uintptr_t)code);
  CHECK(g_traced >= 5 && (uint8_t*)g_trace[2] > code && (uint8_t*)g_trace[2] < code + sizeof kCode && same_name(g_trace[3], "through") && same_name(g_trace[4], "described_code"));
  __deregister_frame(frames + 20);
  CHECK(!_Unwind_FindEnclosingFunction(code + 1) && munmap(code, 4096) == 0);
  return 0;
}
#pragma clang attribute pop
