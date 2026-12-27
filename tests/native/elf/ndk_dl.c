// dlfcn.h and android/dlext.h (dl.cpp): versions, the scope of RTLD_DEFAULT and RTLD_NEXT, libraries read from a
// descriptor or put in memory the caller reserved. The libraries are linker.c's. Expected results are bionic's
// (android-17.0.0_r1). Each function returns 0, or the line of the first check that failed; each runs in a process
// where nothing else is loaded (tests/unit/dl_process.h, which writes the files of /data).
#include <stddef.h>
#include <stdint.h>

#define CHECK(c) do { if (!(c)) return __LINE__; } while (0)
#ifdef __aarch64__
#define LIB(name) "libaa_arm64link" name ".so"
#else
#define LIB(name) "libaa_link" name ".so"
#endif
#define RTLD_DEFAULT ((void*)0)
#define RTLD_NEXT ((void*)-1L)
enum { RTLD_LAZY = 1, RTLD_NOW = 2, RTLD_NOLOAD = 4, RTLD_GLOBAL = 0x100 };
enum { RESERVED_ADDRESS = 1, ADDRESS_HINT = 2, WRITE_RELRO = 4, USE_RELRO = 8, USE_FD = 0x10, FD_OFFSET = 0x20, FORCE_LOAD = 0x40, NAMESPACE = 0x200, RECURSIVE = 0x400 };
enum { O_RDONLY = 0, O_WRONLY = 1, O_RDWR = 2, O_CREAT = 0100, O_TRUNC = 01000 };
#define PAGE 4096ul
#define REGION (64 * PAGE)

typedef struct { const char* fname; void* fbase; const char* sname; void* saddr; } Dl_info;
typedef struct { uint64_t flags; void* reserved_addr; size_t reserved_size; int relro_fd, library_fd; int64_t library_fd_offset; void* library_namespace; } android_dlextinfo;
struct phdr { uint32_t type, flags; uint64_t offset, vaddr, paddr, filesz, memsz, align; };
struct dl_phdr_info { uint64_t addr; const char* name; const struct phdr* phdr; uint16_t phnum; unsigned long long adds, subs; size_t tls_modid; void* tls_data; };

extern void *dlopen(const char*, int), *dlsym(void*, const char*), *dlvsym(void*, const char*, const char*), *android_dlopen_ext(const char*, int, const android_dlextinfo*);
extern int dlclose(void*), dladdr(const void*, Dl_info*), dl_iterate_phdr(int (*)(struct dl_phdr_info*, size_t, void*), void*), android_get_application_target_sdk_version(void);
extern char* dlerror(void);
extern int strcmp(const char*, const char*), strncmp(const char*, const char*, size_t), memcmp(const void*, const void*, size_t), snprintf(char*, size_t, const char*, ...), atoi(const char*);
extern size_t strlen(const char*);
extern char* strstr(const char*, const char*);
extern int open(const char*, int, ...), close(int), unlink(const char*), rename(const char*, const char*), memfd_create(const char*, unsigned);
extern long read(int, void*, size_t), write(int, const void*, size_t), lseek(int, long, int);
extern void *mmap(void*, size_t, int, int, int, long), *malloc(size_t);

typedef int (*function)(void);
static int call(void* f) { return f ? ((function)f)() : -1; }
static int failed(void* p, const char* message) {  // p is null, and why: once
  const char* e = dlerror();
  return !p && e && strcmp(e, message) == 0 && !dlerror();
}

// Also defined by linker.c's root library.
int root_value(void) { return 7; }
int own_function(void) { return 8; }
// A wrapper, as those of the libraries that intercept the libc.
int atoi(const char* s) { return ((int (*)(const char*))dlsym(RTLD_NEXT, "atoi"))(s) + 1000; }

int versions(void) {
  CHECK(call(dlsym(dlopen(LIB("user_old"), RTLD_NOW), "user_answer")) == 1);
  void* provider = dlopen(LIB("provider"), RTLD_NOW | RTLD_NOLOAD);
  CHECK(provider);
  CHECK(call(dlsym(provider, "answer")) == 2 && call(dlvsym(provider, "answer", 0)) == 2);
  CHECK(call(dlvsym(provider, "answer", "ONE")) == 1 && call(dlvsym(provider, "answer", "TWO")) == 2);
  CHECK(failed(dlvsym(provider, "answer", "THREE"), "undefined symbol: answer, version THREE"));
  CHECK(failed(dlvsym(provider, "only_two", "ONE"), "undefined symbol: only_two, version ONE"));
  CHECK(failed(dlvsym(provider, 0, "ONE"), "dlsym failed: symbol name is null"));
  void* libc = dlopen("libc.so", RTLD_NOW);
  CHECK(libc && dlvsym(libc, "strlen", "LIBC") && dlvsym(libc, "strlen", "LIBC") == dlsym(libc, "strlen"));
  CHECK(failed(dlvsym(libc, "strlen", "NONE"), "undefined symbol: strlen, version NONE"));
  CHECK(((size_t (*)(const char*))dlvsym(RTLD_DEFAULT, "strlen", "LIBC"))("four") == 4);
  return 0;
}

int scopes(void) {
  CHECK(android_get_application_target_sdk_version() == 10000);
  // The library that calls is found, though it was not loaded with RTLD_GLOBAL.
  CHECK(call(dlsym(RTLD_DEFAULT, "own_function")) == 8 && call(dlsym(RTLD_DEFAULT, "root_value")) == 7);
  CHECK(failed(dlsym(RTLD_NEXT, "own_function"), "undefined symbol: own_function"));
  CHECK(atoi("12") == 1012);
  void* counter = dlopen(LIB("counter"), RTLD_NOW);
  CHECK(counter && call(dlsym(counter, "add_one")) == 1);
  CHECK(failed(dlsym(RTLD_DEFAULT, "add_one"), "undefined symbol: add_one"));
  void* root = dlopen(LIB("root"), RTLD_NOW | RTLD_GLOBAL);
  CHECK(root && call(dlsym(root, "right_value")) == 42);
  // The global libraries come before the caller's own; its dependencies are global too.
  CHECK(call(dlsym(RTLD_DEFAULT, "root_value")) == 40 && call(dlsym(RTLD_NEXT, "root_value")) == 40);
  CHECK(call(dlsym(RTLD_DEFAULT, "same")) == 1);
  // The program: what is global, not the caller's.
  void* program = dlopen(0, RTLD_NOW);
  CHECK(program && program == dlopen(0, RTLD_LAZY));
  CHECK(call(dlsym(program, "root_value")) == 40 && dlsym(program, "strlen"));
  CHECK(failed(dlsym(program, "own_function"), "undefined symbol: own_function"));
  // A system library has its own handle, and nothing of the application's.
  void* libc = dlopen("libc.so", RTLD_NOW);
  CHECK(libc && libc != program && libc == dlopen("/system/lib64/libc.so", RTLD_NOW) && libc != dlopen("libm.so", RTLD_NOW));
  CHECK(failed(dlsym(libc, "root_value"), "undefined symbol: root_value"));
  CHECK(dlclose(libc) == 0 && dlclose(program) == 0);
  CHECK(dlclose(&program) == -1 && strncmp(dlerror(), "dlclose failed: invalid handle: 0x", 34) == 0);
  CHECK(!dlsym(&program, "strlen") && strncmp(dlerror(), "dlsym failed: invalid handle: 0x", 32) == 0);
  return 0;
}

// For an application whose targetSdkVersion is under 23.
int old_scopes(void) {
  CHECK(android_get_application_target_sdk_version() == 22);
  CHECK(dlopen(LIB("counter"), RTLD_NOW) && call(dlsym(RTLD_DEFAULT, "add_one")) == 1);
  return 0;
}

static void* from(const char* name, int flags, uint64_t extended, int fd, int64_t offset) {
  const android_dlextinfo info = {.flags = extended, .library_fd = fd, .library_fd_offset = offset};
  return android_dlopen_ext(name, flags, &info);
}
static int copy(int in, int out) {
  static char buffer[PAGE];
  long n;
  while ((n = read(in, buffer, sizeof buffer)) > 0) {
    if (write(out, buffer, (size_t)n) != n) return -1;
  }
  return (int)n;
}

int descriptors(void) {
  const int fd = open("/data/counter.so", O_RDONLY);
  CHECK(fd >= 0);
  CHECK(failed(from("thing", RTLD_NOW | RTLD_NOLOAD, USE_FD, fd, 0), "dlopen failed: library \"thing\" wasn't loaded and RTLD_NOLOAD prevented it"));
  void* counter = from("thing", RTLD_NOW, USE_FD, fd, 0);
  CHECK(counter && call(dlsym(counter, "add_one")) == 1);
  Dl_info info;
  CHECK(dladdr(dlsym(counter, "add_one"), &info) && strcmp(info.fname, "/data/counter.so") == 0 && strcmp(info.sname, "add_one") == 0);
  // The same file is the same library, whatever it is called; its DT_SONAME finds it too.
  CHECK(from("other", RTLD_NOW, USE_FD, fd, 0) == counter && dlopen("/data/counter.so", RTLD_NOW) == counter);
  CHECK(dlopen("/data/link.so", RTLD_NOW) == counter && dlopen(LIB("counter"), RTLD_NOW) == counter);
  CHECK(android_dlopen_ext("/data/counter.so", RTLD_NOW, 0) == counter);
  void* again = from("thing", RTLD_NOW, USE_FD | FORCE_LOAD, fd, 0);
  CHECK(again && again != counter && call(dlsym(again, "add_one")) == 1 && call(dlsym(counter, "add_one")) == 2);
  // Another file in its place.
  CHECK(rename("/data/second.so", "/data/counter.so") == 0);
  void* second = dlopen("/data/counter.so", RTLD_NOW);
  CHECK(second && second != counter && second != again && call(dlsym(second, "add_one")) == 1);
  CHECK(close(fd) == 0 && call(dlsym(counter, "add_one")) == 3);
  // From the middle of a file.
  const int packed = open("/data/packed.bin", O_RDONLY);
  void* inside = from("inside", RTLD_NOW, USE_FD | FD_OFFSET, packed, PAGE);
  CHECK(inside && inside != counter && call(dlsym(inside, "add_one")) == 1);
  CHECK(from("inside", RTLD_NOW, USE_FD | FD_OFFSET, packed, PAGE) == inside);
  CHECK(failed(from("x", RTLD_NOW, USE_FD | FD_OFFSET, packed, 100), "dlopen failed: file offset for the library \"x\" is not page-aligned: 100"));
  CHECK(failed(from("x", RTLD_NOW, USE_FD | FD_OFFSET, packed, -4096), "dlopen failed: file offset for the library \"x\" is negative: -4096"));
  char message[200];
  snprintf(message, sizeof message, "dlopen failed: file offset for the library \"x\" >= file size: 1048576 >= %ld", lseek(packed, 0, 2));
  CHECK(failed(from("x", RTLD_NOW, USE_FD | FD_OFFSET, packed, 1 << 20), message));
  CHECK(close(packed) == 0);
  CHECK(failed(from("x", RTLD_NOW, USE_FD, 999, 0), "dlopen failed: unable to stat file for the library \"x\": Bad file descriptor"));
  // Shared memory that the application filled.
  const int file = open("/data/counter.so", O_RDONLY), memory = memfd_create("filled", 0);
  CHECK(file >= 0 && memory >= 0 && copy(file, memory) == 0);
  void* filled = from("x", RTLD_NOW, USE_FD, memory, 0);
  CHECK(filled && filled != second && call(dlsym(filled, "add_one")) == 1);
  CHECK(dladdr(dlsym(filled, "add_one"), &info) && strcmp(info.fname, "/memfd:filled (deleted)") == 0);
  const int empty = memfd_create("filled", 0);
  CHECK(failed(from("x", RTLD_NOW, USE_FD, empty, 0), "dlopen failed: file offset for the library \"x\" >= file size: 0 >= 0"));
  return 0;
}

int refusals(void) {
  CHECK(failed(dlopen("thing", 0x40000), "dlopen failed: invalid flags to dlopen: 40000"));
  CHECK(failed(from("x", RTLD_NOW, 0x80, 0, 0), "dlopen failed: invalid extended flags to android_dlopen_ext: 0x80"));
  CHECK(failed(from("x", RTLD_NOW, FD_OFFSET, 0, 0), "dlopen failed: invalid extended flag combination (ANDROID_DLEXT_USE_LIBRARY_FD_OFFSET without ANDROID_DLEXT_USE_LIBRARY_FD): 0x20"));
  CHECK(failed(from("x", RTLD_NOW, NAMESPACE, 0, 0), "dlopen failed: ANDROID_DLEXT_USE_NAMESPACE is set but extinfo->library_namespace is null"));
  CHECK(failed(dlopen("/data/nothing.so", RTLD_NOW), "dlopen failed: library \"/data/nothing.so\" not found"));
  return 0;
}

static uintptr_t start_of(void* library, const char* symbol) {
  Dl_info info;
  return dladdr(dlsym(library, symbol), &info) ? (uintptr_t)info.fbase : 0;
}

int reserved_memory(void) {
  char* region = mmap(0, REGION, 0 /* PROT_NONE */, 0x22, -1, 0);
  CHECK(region != (char*)-1);
  android_dlextinfo info = {.flags = RESERVED_ADDRESS, .reserved_addr = region + PAGE, .reserved_size = REGION - PAGE};
  void* counter = android_dlopen_ext(LIB("counter"), RTLD_NOW, &info);
  CHECK(counter && start_of(counter, "add_one") == (uintptr_t)region + PAGE && call(dlsym(counter, "add_one")) == 1);
  // Too small: refused, or elsewhere for a hint.
  info.reserved_addr = region + REGION - PAGE, info.reserved_size = PAGE;
  info.flags = RESERVED_ADDRESS | FORCE_LOAD;
  CHECK(!android_dlopen_ext("/data/counter.so", RTLD_NOW, &info));
  const char* e = dlerror();
  CHECK(strncmp(e, "dlopen failed: reserved address space ", 38) == 0 && strstr(e, " bytes needed for \"/data/counter.so\""));
  info.flags = ADDRESS_HINT | FORCE_LOAD;
  void* elsewhere = android_dlopen_ext("/data/counter.so", RTLD_NOW, &info);
  CHECK(elsewhere && elsewhere != counter);
  const uintptr_t at = start_of(elsewhere, "add_one");
  CHECK(at && (at < (uintptr_t)region || at >= (uintptr_t)region + REGION));
  // With its dependencies, one after the other.
  char* other = mmap(0, REGION, 0, 0x22, -1, 0);
  info = (android_dlextinfo){.flags = RESERVED_ADDRESS | RECURSIVE, .reserved_addr = other, .reserved_size = REGION};
  void* root = android_dlopen_ext(LIB("root"), RTLD_NOW, &info);
  CHECK(root && call(dlsym(root, "right_value")) == 42);
  const uintptr_t first = start_of(root, "root_value"), second = start_of(root, "left_value"), third = start_of(root, "right_value");
  CHECK(first == (uintptr_t)other && second > first && third > second && third < (uintptr_t)other + REGION);
  return 0;
}

static int relro_of(struct dl_phdr_info* info, size_t size, void* data) {
  uintptr_t* range = data;
  if (!strstr(info->name, "linkroot") || size != sizeof *info) return 0;
  for (int i = 0; i < info->phnum; ++i) {
    if (info->phdr[i].type != 0x6474e552) continue;
    range[0] = (info->addr + info->phdr[i].vaddr) & ~(PAGE - 1);
    range[1] = (info->addr + info->phdr[i].vaddr + info->phdr[i].memsz + PAGE - 1) & ~(PAGE - 1);
    return 1;
  }
  return 0;
}

int shared_relro(void) {
  static char bytes[8 * PAGE];
  const int fd = open("/data/relro", O_RDWR | O_CREAT | O_TRUNC, 0600);
  CHECK(fd >= 0);
  android_dlextinfo info = {.flags = WRITE_RELRO, .relro_fd = fd};
  CHECK(android_dlopen_ext(LIB("root"), RTLD_NOW, &info));
  uintptr_t range[2] = {0, 0};
  CHECK(dl_iterate_phdr(relro_of, range) == 1 && range[1] > range[0]);
  const long size = (long)(range[1] - range[0]);
  // That of the library alone, relocated.
  CHECK(lseek(fd, 0, 2) == size && size <= (long)sizeof bytes && lseek(fd, 0, 0) == 0);
  CHECK(read(fd, bytes, sizeof bytes) == size && memcmp(bytes, (void*)range[0], (size_t)size) == 0);
  info.flags = USE_RELRO | FORCE_LOAD;
  CHECK(android_dlopen_ext("/data/counter.so", RTLD_NOW, &info));
  info.relro_fd = 999;
  CHECK(failed(android_dlopen_ext("/data/counter.so", RTLD_NOW, &info), "dlopen failed: failed mapping GNU RELRO section for \"/data/counter.so\": Bad file descriptor"));
  const int write_only = open("/data/relro2", O_WRONLY | O_CREAT, 0600);
  info.flags = WRITE_RELRO | FORCE_LOAD, info.relro_fd = write_only;
  CHECK(failed(android_dlopen_ext("/data/counter.so", RTLD_NOW, &info), "dlopen failed: failed serializing GNU RELRO section for \"/data/counter.so\": Permission denied"));
  return 0;
}

// Control flow integrity between libraries: this one has a __cfi_check, which only notes what it is asked.
static struct { uint64_t type; void *function, *diagnostics; int count; } asked;
void __cfi_check(uint64_t type, void* function, void* diagnostics) {
  asked.type = type, asked.function = function, asked.diagnostics = diagnostics;
  ++asked.count;
}
static int asked_once(uint64_t type, void* function, void* diagnostics) {
  const int ok = asked.count == 1 && asked.type == type && asked.function == function && asked.diagnostics == diagnostics;
  asked.count = 0;
  return ok;
}
struct sigaction { int flags; void (*handler)(int); unsigned long mask; void (*restorer)(void); };
extern int sigaction(int, const struct sigaction*, struct sigaction*), sigsetjmp(long*, int) __attribute__((returns_twice));
extern void siglongjmp(long*, int) __attribute__((noreturn)), __cfi_slowpath(uint64_t, void*), __cfi_slowpath_diag(uint64_t, void*, void*);
extern size_t __cfi_shadow_size(void);
static long out[64];
static void stopped(int sig) { siglongjmp(out, sig); }

// How many times it was asked since the last call.
int times_asked(void) {
  const int times = asked.count;
  asked.count = 0;
  return times;
}
int control_flow(void) {
  CHECK(__cfi_shadow_size() == 0x7fffffff);
  __cfi_slowpath(5, (void*)own_function);
  CHECK(asked_once(5, (void*)own_function, 0));
  __cfi_slowpath_diag(6, (void*)own_function, out);
  CHECK(asked_once(6, (void*)own_function, out));
  // A library without a __cfi_check, and the libc, may be called.
  void* add_one = dlsym(dlopen(LIB("counter"), RTLD_NOW), "add_one");
  __cfi_slowpath(7, add_one);
  __cfi_slowpath(8, dlsym(RTLD_DEFAULT, "strlen"));
  __cfi_slowpath(8, dlsym(RTLD_DEFAULT, "strlen"));
  CHECK(asked.count == 0);
  // What is no code: the caller's own check refuses it.
  void* block = malloc(16);
  __cfi_slowpath(9, block);
  CHECK(asked_once(9, block, 0));
  __cfi_slowpath_diag(10, 0, block);
  CHECK(asked_once(10, 0, block));
  // A library that the compiler built so: its call of ours asks with the type int(void).
  void* cfi = dlopen(LIB("cfi"), RTLD_NOW);
  CHECK(cfi);
  int (*call_it)(void*) = (int (*)(void*))dlsym(cfi, "call_it");
  CHECK(call_it((void*)own_function) == 8 && asked.type != 0);
  CHECK(asked_once(asked.type, (void*)own_function, 0));
  CHECK(call_it(add_one) == 1 && call_it(dlsym(cfi, "right")) == 6 && asked.count == 0);
  // One of its own functions with another type stops it.
  const struct sigaction act = {0, stopped, 0, 0};
  enum { SIGILL = 4, SIGTRAP = 5 };
  CHECK(sigaction(SIGILL, &act, 0) == 0 && sigaction(SIGTRAP, &act, 0) == 0);
  const int sig = sigsetjmp(out, 1);
  if (!sig) {
    call(dlsym(cfi, "call_wrong"));
    return __LINE__;
  }
#ifdef __aarch64__
  CHECK(sig == SIGTRAP);
#else
  CHECK(sig == SIGILL);
#endif
  return 0;
}
