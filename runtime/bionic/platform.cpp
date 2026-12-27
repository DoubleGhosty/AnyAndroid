// Small headers of libc at android-17.0.0_r1: mntent.h, utmp.h, nl_types.h (Android keeps neither of the last two:
// functions that find nothing), sys/ipc.h's ftok, android/crash_detail.h, bionic's own mallopt (platform/bionic/malloc.h), sys/thread_properties.h.
#include <algorithm>
#include <atomic>
#include <cstdint>
#include <cstring>
#include <mutex>
#include <string>
#include <vector>

#include "bionic/files.h"
#include "bionic/internal.h"
#include "elf/elf_tls.h"

namespace aa::bionic {

namespace {

template <typename R, typename... A>
R shim(const char* name, A... args) {
  return reinterpret_cast<R(AA_SYSV*)(A...)>(lookup(name))(args...);
}

// --- mntent.h ---------------------------------------------------------------------------------------------

struct Mntent {
  char *fsname, *dir, *type, *options;
  int frequency, pass;
};
// "proc /proc proc rw,nosuid 0 0": a line without its two numbers is passed over.
Mntent* AA_SYSV bi_getmntent_r(void* file, Mntent* e, char* line, int size) {
  *e = {};
  while (shim<char*>("fgets", line, size, file)) {
    char* at = line;
    const auto skip = [&](bool blank) {
      const auto is_blank = [](char c) { return c == ' ' || (c >= '\t' && c <= '\r'); };
      while (*at && is_blank(*at) == blank) ++at;
    };
    char** const words[] = {&e->fsname, &e->dir, &e->type, &e->options};
    char* ends[4];
    bool good = true;
    for (int i = 0; i < 4; ++i) {
      skip(true);
      *words[i] = at;
      skip(false);
      ends[i] = at;
      good = good && ends[i] != *words[i];
    }
    for (int* number : {&e->frequency, &e->pass}) {
      if (!good) break;
      char* end;
      *number = int(parse_integer<int64_t>(at, &end, 10));
      good = end != at;
      at = end;
    }
    if (!good) continue;
    for (char* end : ends) *end = 0;
    return e;
  }
  return nullptr;
}
Mntent* AA_SYSV bi_getmntent(void* file) {
  thread_local Mntent entry;
  thread_local char line[1024];
  return bi_getmntent_r(file, &entry, line, sizeof line);
}
int AA_SYSV bi_endmntent(void* file) {
  if (file) shim<int>("fclose", file);
  return 1;
}
char* AA_SYSV bi_hasmntopt(const Mntent* e, const char* option) {
  const size_t length = std::strlen(option);
  char* const end = e->options + std::strlen(e->options);
  for (char* at = e->options; at && at + length <= end;) {
    if (!std::memcmp(at, option, length) && (!at[length] || at[length] == ',' || at[length] == '=')) return at;
    at = std::strchr(at, ',');
    if (at) ++at;
  }
  return nullptr;
}

// --- utmp.h, nl_types.h, sys/ipc.h ------------------------------------------------------------------------------

void AA_SYSV bi_no_effect() {}
void* AA_SYSV bi_nothing() { return nullptr; }
int AA_SYSV bi_utmpname(const char*) { return fail(95); }  // ENOTSUP

void* AA_SYSV bi_catopen(const char*, int) { return reinterpret_cast<void*>(intptr_t(-1)); }
const char* AA_SYSV bi_catgets(void*, int, int, const char* message) { return message; }
int AA_SYSV bi_catclose(void*) { return fail(kEBADF); }

int AA_SYSV bi_ftok(const char* path, int id) {
  LinuxStat st;
  if (shim<int>("stat", path, &st) == -1) return -1;
  return int((uint32_t(id) & 0xff) << 24 | (uint32_t(st.st_dev) & 0xff) << 16 | (uint32_t(st.st_ino) & 0xffff));
}

// --- android/crash_detail.h -------------------------------------------------------------------------------------------

// Never freed: an unregistered one is reused.
struct CrashDetail {
  const char *name, *data;
  size_t name_size, data_size;
  bool registered;
};
std::mutex g_details_lock;
std::vector<CrashDetail*>& details() {
  static auto* v = new std::vector<CrashDetail*>();
  return *v;
}
CrashDetail* AA_SYSV bi_crash_detail_register(const char* name, size_t name_size, const char* data, size_t data_size) {
  std::lock_guard<std::mutex> guard(g_details_lock);
  std::vector<CrashDetail*>& all = details();
  auto it = std::find_if(all.begin(), all.end(), [](const CrashDetail* d) { return !d->registered; });
  if (it == all.end()) it = all.insert(all.end(), new CrashDetail());
  **it = {name, data, name_size, data_size, true};
  return *it;
}
void AA_SYSV bi_crash_detail_unregister(CrashDetail* d) {
  std::lock_guard<std::mutex> guard(g_details_lock);
  if (d) *d = {};
}
void AA_SYSV bi_crash_detail_replace_data(CrashDetail* d, const char* data, size_t size) {
  std::lock_guard<std::mutex> guard(g_details_lock);
  d->data = data, d->data_size = size;
}
void AA_SYSV bi_crash_detail_replace_name(CrashDetail* d, const char* name, size_t size) {
  std::lock_guard<std::mutex> guard(g_details_lock);
  d->name = name, d->name_size = size;
}

// --- android_mallopt --------------------------------------------------------------------------------------------------

// The process is an application's, not profileable from a shell. No allocation limit, no leak records
// (libc_malloc_debug), no GWP-ASan: refused.
bool AA_SYSV bi_android_mallopt(int option, void* arg, size_t size) {
  constexpr int kZygoteChildProfiling = 1, kResetHooks = 2, kLimit = 3, kZygoteChild = 4, kWriteLeaks = 5, kGetLeaks = 6, kFreeLeaks = 7,
                kProfileable = 9, kGwpAsan = 10, kMemtagStack = 11, kDecayTime = 12;
  const auto check = [&](bool good) {
    if (!good) set_errno(kEINVAL);
    return good;
  };
  switch (option) {
    case kZygoteChildProfiling: case kResetHooks: case kZygoteChild: return check(!arg && !size);
    case kProfileable: case kMemtagStack: case kDecayTime:
      if (!check(arg && size == sizeof(bool))) return false;
      *static_cast<bool*>(arg) = option == kDecayTime && decay_time_enabled();
      return true;
    case kLimit: case kWriteLeaks: case kFreeLeaks: case kGwpAsan:
      if (!check(arg && size)) return false;
      [[fallthrough]];
    case kGetLeaks: default: set_errno(95); return false;  // ENOTSUP
  }
}

// --- sys/thread_properties.h and the stack protector --------------------------------------------------------------

void AA_SYSV bi_static_tls_bounds(void** begin, void** end) {
  *begin = reinterpret_cast<void*>(elf::thread_pointer());
  *end = static_cast<void**>(*begin) + elf::kBionicTlsSlots;
}
std::mutex g_exit_lock;
std::vector<void(AA_SYSV*)()>& exit_callbacks() {
  static auto* v = new std::vector<void(AA_SYSV*)()>();
  return *v;
}
void AA_SYSV bi_thread_exit_callback(void(AA_SYSV* callback)()) {
  std::lock_guard<std::mutex> guard(g_exit_lock);
  exit_callbacks().push_back(callback);
}
// Only the calling thread's: Linux lets no thread read another of its own process (ptrace).
void AA_SYSV bi_iterate_dynamic_tls(int tid, void(AA_SYSV* callback)(void*, void*, size_t, void*), void* arg) {
  if (tid != shim<int>("gettid")) return;
  elf::for_each_tls_block([&](void* begin, void* end, size_t module) { callback(begin, end, module, arg); });
}
void AA_SYSV bi_dynamic_tls_listeners(elf::TlsListener created, elf::TlsListener destroyed) {
  elf::set_tls_listeners(created, destroyed);
}

void* g_malloc_hooks[4];  // __malloc_hook and its kin: read by libc_malloc_hooks.so alone, for a debugging property

}  // namespace

// What a crash report adds to the abort message (debuggerd's lines).
std::string crash_details() {
  std::lock_guard<std::mutex> guard(g_details_lock);
  std::string lines;
  for (const CrashDetail* d : details()) {
    if (!d->registered) continue;
    lines += "\nExtra crash detail: " + std::string(d->name, d->name_size) + ": '" + std::string(d->data, d->data_size) + "'";
  }
  return lines;
}

// pthread_exit, after the keys: the thread's TLS blocks go, then the callbacks, from the last registered
// (__notify_thread_exit_callbacks).
void end_of_thread() {
  elf::free_tls_blocks();
  std::vector<void(AA_SYSV*)()> callbacks;
  {
    std::lock_guard<std::mutex> guard(g_exit_lock);
    callbacks = exit_callbacks();
  }
  for (auto it = callbacks.rbegin(); it != callbacks.rend(); ++it) (*it)();
}

void forget_registered() {
  {
    std::lock_guard<std::mutex> guard(g_exit_lock);
    exit_callbacks().clear();
  }
  elf::set_tls_listeners(nullptr, nullptr);
  std::lock_guard<std::mutex> guard(g_details_lock);
  for (CrashDetail* d : details()) *d = {};
}

void add_platform(Table& t) {
  t["getmntent"] = addr(&bi_getmntent);
  t["getmntent_r"] = addr(&bi_getmntent_r);
  t["setmntent"] = t["fopen"];
  t["endmntent"] = addr(&bi_endmntent);
  t["hasmntopt"] = addr(&bi_hasmntopt);
  t["setutent"] = t["endutent"] = addr(&bi_no_effect);
  t["getutent"] = t["pututline"] = addr(&bi_nothing);
  t["utmpname"] = addr(&bi_utmpname);
  t["catopen"] = addr(&bi_catopen);
  t["catgets"] = addr(&bi_catgets);
  t["catclose"] = addr(&bi_catclose);
  t["ftok"] = addr(&bi_ftok);
  t["android_crash_detail_register"] = addr(&bi_crash_detail_register);
  t["android_crash_detail_unregister"] = addr(&bi_crash_detail_unregister);
  t["android_crash_detail_replace_data"] = addr(&bi_crash_detail_replace_data);
  t["android_crash_detail_replace_name"] = addr(&bi_crash_detail_replace_name);
  t["android_mallopt"] = addr(&bi_android_mallopt);
  t["__libc_get_static_tls_bounds"] = addr(&bi_static_tls_bounds);
  t["__libc_register_thread_exit_callback"] = addr(&bi_thread_exit_callback);
  t["__libc_iterate_dynamic_tls"] = addr(&bi_iterate_dynamic_tls);
  t["__libc_register_dynamic_tls_listeners"] = addr(&bi_dynamic_tls_listeners);
  t["__stack_chk_guard"] = elf::stack_guard_variable();
  t["android_reset_stack_guards"] = addr(&elf::reset_stack_guard);
  int hook = 0;
  for (const char* name : {"__malloc_hook", "__realloc_hook", "__free_hook", "__memalign_hook"}) t[name] = &g_malloc_hooks[hook++];
}

}  // namespace aa::bionic
