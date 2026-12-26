// The printf family (stdio.h, wchar.h), perror, err.h and error.h over the shims' formatting
// (format.cpp), after bionic's stdio.cpp, fortify.cpp, err.cpp and error.cpp and OpenBSD's
// vswprintf.c (android-17.0.0_r1). A conversion that fails (-1, errno) leaves what was written
// before it.

#include <climits>
#include <cstdlib>
#include <cstring>
#include <string>

#include "bionic/internal.h"
#include "bionic/stream.h"

namespace aa::bionic {

namespace {

// A variadic function by the one that takes a va_list.
#define FORWARD(last, call)     \
  AA_SYSV_VA_START(list, last); \
  auto* ap = AA_SYSV_VA_PTR(list); \
  const int r = call;           \
  AA_SYSV_VA_END(list);         \
  return r

// --- To strings -----------------------------------------------------------------------------------

int AA_SYSV bi_vsnprintf(char* s, size_t n, const char* fmt, SysvVaList* ap) {
  if (n > size_t(INT64_MAX)) fortify_fatal("vsnprintf: size " + std::to_string(n) + " > SSIZE_MAX");
  std::string text;
  const int r = format(text, fmt, ap, n ? n - 1 : 0);
  if (n) std::memcpy(s, text.c_str(), text.size() + 1);
  return r;
}
int AA_SYSV bi_snprintf(char* s, size_t n, const char* fmt, ...) { FORWARD(fmt, bi_vsnprintf(s, n, fmt, ap)); }
int AA_SYSV bi_vsprintf(char* s, const char* fmt, SysvVaList* ap) { return bi_vsnprintf(s, INT64_MAX, fmt, ap); }
int AA_SYSV bi_sprintf(char* s, const char* fmt, ...) { FORWARD(fmt, bi_vsprintf(s, fmt, ap)); }
int AA_SYSV bi_vasprintf(char** out, const char* fmt, SysvVaList* ap) {
  std::string text;
  const int r = format(text, fmt, ap);
  if (r == -1) return -1;
  auto* p = static_cast<char*>(allocate(text.size() + 1));
  if (!p) return -1;
  std::memcpy(p, text.c_str(), text.size() + 1);
  *out = p;
  return r;
}
int AA_SYSV bi_asprintf(char** out, const char* fmt, ...) { FORWARD(fmt, bi_vasprintf(out, fmt, ap)); }

// OpenBSD's: -1 when the text does not fit with its NUL.
int AA_SYSV bi_vswprintf(char32_t* s, size_t n, const char32_t* fmt, SysvVaList* ap) {
  if (n == 0) return fail(kEINVAL);
  std::u32string text;
  const int r = format(text, fmt, ap, n);
  if (r == -1) return -1;
  if (text.size() >= n) text.resize(n - 1);
  std::memcpy(s, text.c_str(), (text.size() + 1) * 4);
  return size_t(r) >= n ? fail(kEOVERFLOW) : r;
}
int AA_SYSV bi_swprintf(char32_t* s, size_t n, const char32_t* fmt, ...) { FORWARD(fmt, bi_vswprintf(s, n, fmt, ap)); }

// --- To streams -----------------------------------------------------------------------------------

int AA_SYSV bi_vfprintf(Stream* f, const char* fmt, SysvVaList* ap) {
  StreamGuard guard(checked(f, "vfprintf"));
  f->orient(-1);
  if (!f->begin_writing()) return -1;
  std::string text;
  const int r = format(text, fmt, ap);
  return f->write(text.data(), text.size()) == text.size() ? r : -1;
}
int AA_SYSV bi_fprintf(Stream* f, const char* fmt, ...) { FORWARD(fmt, bi_vfprintf(f, fmt, ap)); }
int AA_SYSV bi_vprintf(const char* fmt, SysvVaList* ap) { return bi_vfprintf(&standard_output(), fmt, ap); }
int AA_SYSV bi_printf(const char* fmt, ...) { FORWARD(fmt, bi_vprintf(fmt, ap)); }

int AA_SYSV bi_vfwprintf(Stream* f, const char32_t* fmt, SysvVaList* ap) {
  StreamGuard guard(checked(f, "vfwprintf"));
  f->orient(1);
  if (!f->begin_writing()) return -1;
  std::u32string text;
  const int r = format(text, fmt, ap);
  for (const char32_t c : text) {
    if (f->put_wide(c) == kWeof) return -1;
  }
  return r;
}
int AA_SYSV bi_fwprintf(Stream* f, const char32_t* fmt, ...) { FORWARD(fmt, bi_vfwprintf(f, fmt, ap)); }
int AA_SYSV bi_vwprintf(const char32_t* fmt, SysvVaList* ap) { return bi_vfwprintf(&standard_output(), fmt, ap); }
int AA_SYSV bi_wprintf(const char32_t* fmt, ...) { FORWARD(fmt, bi_vwprintf(fmt, ap)); }

int AA_SYSV bi_vdprintf(int fd, const char* fmt, SysvVaList* ap) {
  std::string text;
  const int r = format(text, fmt, ap);
  for (size_t done = 0; done < text.size();) {
    const int64_t n = fd_write(fd, text.data() + done, text.size() - done);
    if (n <= 0) return -1;
    done += size_t(n);
  }
  return r;
}
int AA_SYSV bi_dprintf(int fd, const char* fmt, ...) { FORWARD(fmt, bi_vdprintf(fd, fmt, ap)); }

// --- FORTIFY --------------------------------------------------------------------------------------

void check_write(const char* fn, size_t claim, size_t actual) {
  if (claim > actual) {
    fortify_fatal(std::string(fn) + ": prevented " + std::to_string(claim) + "-byte write into " +
                  std::to_string(actual) + "-byte buffer");
  }
}
int AA_SYSV bi_vsnprintf_chk(char* s, size_t n, int, size_t dst_len, const char* fmt, SysvVaList* ap) {
  check_write("vsnprintf", n, dst_len);
  return bi_vsnprintf(s, n, fmt, ap);
}
int AA_SYSV bi_snprintf_chk(char* s, size_t n, int flags, size_t dst_len, const char* fmt, ...) {
  FORWARD(fmt, bi_vsnprintf_chk(s, n, flags, dst_len, fmt, ap));
}
int AA_SYSV bi_vsprintf_chk(char* s, int, size_t dst_len, const char* fmt, SysvVaList* ap) {
  const int r = bi_vsnprintf(s, dst_len == SIZE_MAX ? size_t(INT64_MAX) : dst_len, fmt, ap);
  check_write("vsprintf", size_t(int64_t(r)) + 1, dst_len);
  return r;
}
int AA_SYSV bi_sprintf_chk(char* s, int flags, size_t dst_len, const char* fmt, ...) {
  FORWARD(fmt, bi_vsprintf_chk(s, flags, dst_len, fmt, ap));
}

// --- Error messages -------------------------------------------------------------------------------

std::string error_message(int e) {
  const char* text = error_text(e);
  return text ? text : "Unknown error " + std::to_string(e);
}
}  // namespace
void complain(const std::string& text) {
  {
    Stream& out = standard_output();
    StreamGuard guard(out);
    out.flush();
  }
  Stream& f = standard_error();
  StreamGuard guard(f);
  f.write(text.data(), text.size());
}
void warn_line(const std::string& message) { complain(std::string(program_name()) + ": " + message + "\n"); }
namespace {
void AA_SYSV bi_perror(const char* msg) {
  const int e = error_number();
  complain(std::string(msg ? msg : "") + (msg && *msg ? ": " : "") + error_message(e) + "\n");
}

void report(bool show_errno, const char* fmt, SysvVaList* ap) {
  const int e = error_number();
  std::string text = std::string(program_name()) + ": ";
  if (fmt) {
    format(text, fmt, ap);
    if (show_errno) text += ": ";
  }
  if (show_errno) text += error_message(e);
  complain(text + "\n");
}
void AA_SYSV bi_vwarn(const char* fmt, SysvVaList* ap) { report(true, fmt, ap); }
void AA_SYSV bi_vwarnx(const char* fmt, SysvVaList* ap) { report(false, fmt, ap); }
void AA_SYSV bi_warn(const char* fmt, ...) {
  AA_SYSV_VA_START(ap, fmt);
  report(true, fmt, AA_SYSV_VA_PTR(ap));
  AA_SYSV_VA_END(ap);
}
void AA_SYSV bi_warnx(const char* fmt, ...) {
  AA_SYSV_VA_START(ap, fmt);
  report(false, fmt, AA_SYSV_VA_PTR(ap));
  AA_SYSV_VA_END(ap);
}
[[noreturn]] void AA_SYSV bi_verr(int status, const char* fmt, SysvVaList* ap) {
  report(true, fmt, ap);
  exit_process(status);
}
[[noreturn]] void AA_SYSV bi_verrx(int status, const char* fmt, SysvVaList* ap) {
  report(false, fmt, ap);
  exit_process(status);
}
[[noreturn]] void AA_SYSV bi_err(int status, const char* fmt, ...) {
  AA_SYSV_VA_START(ap, fmt);
  bi_verr(status, fmt, AA_SYSV_VA_PTR(ap));
}
[[noreturn]] void AA_SYSV bi_errx(int status, const char* fmt, ...) {
  AA_SYSV_VA_START(ap, fmt);
  bi_verrx(status, fmt, AA_SYSV_VA_PTR(ap));
}

unsigned g_error_message_count = 0;
void(AA_SYSV* g_error_print_progname)() = nullptr;
int g_error_one_per_line = 0;

void error_report(int status, int e, const std::string& where, const char* fmt, SysvVaList* ap) {
  ++g_error_message_count;
  std::string text;
  if (g_error_print_progname) g_error_print_progname();
  else text = std::string(program_name()) + ":";
  text += where;
  format(text, fmt, ap);
  if (e) text += ": " + error_message(e);
  complain(text + "\n");
  if (status) exit_process(status);
}
void AA_SYSV bi_verror(int status, int e, const char* fmt, SysvVaList* ap) { error_report(status, e, " ", fmt, ap); }
void AA_SYSV bi_error(int status, int e, const char* fmt, ...) {
  AA_SYSV_VA_START(ap, fmt);
  bi_verror(status, e, fmt, AA_SYSV_VA_PTR(ap));
  AA_SYSV_VA_END(ap);
}
void AA_SYSV bi_verror_at_line(int status, int e, const char* file, unsigned line, const char* fmt, SysvVaList* ap) {
  if (g_error_one_per_line) {
    static const char* last_file = nullptr;
    static unsigned last_line = 0;
    if (last_line == line && last_file && !std::strcmp(last_file, file)) return;
    last_file = file, last_line = line;
  }
  error_report(status, e, std::string(file) + ":" + std::to_string(int(line)) + ": ", fmt, ap);
}
void AA_SYSV bi_error_at_line(int status, int e, const char* file, unsigned line, const char* fmt, ...) {
  AA_SYSV_VA_START(ap, fmt);
  bi_verror_at_line(status, e, file, line, fmt, AA_SYSV_VA_PTR(ap));
  AA_SYSV_VA_END(ap);
}

}  // namespace

void add_print(Table& t) {
  t["vsnprintf"] = addr(&bi_vsnprintf);
  t["snprintf"] = addr(&bi_snprintf);
  t["vsprintf"] = addr(&bi_vsprintf);
  t["sprintf"] = addr(&bi_sprintf);
  t["vasprintf"] = addr(&bi_vasprintf);
  t["asprintf"] = addr(&bi_asprintf);
  t["vswprintf"] = addr(&bi_vswprintf);
  t["swprintf"] = addr(&bi_swprintf);
  t["vfprintf"] = addr(&bi_vfprintf);
  t["fprintf"] = addr(&bi_fprintf);
  t["vprintf"] = addr(&bi_vprintf);
  t["printf"] = addr(&bi_printf);
  t["vfwprintf"] = addr(&bi_vfwprintf);
  t["fwprintf"] = addr(&bi_fwprintf);
  t["vwprintf"] = addr(&bi_vwprintf);
  t["wprintf"] = addr(&bi_wprintf);
  t["vdprintf"] = addr(&bi_vdprintf);
  t["dprintf"] = addr(&bi_dprintf);
  t["__vsnprintf_chk"] = addr(&bi_vsnprintf_chk);
  t["__snprintf_chk"] = addr(&bi_snprintf_chk);
  t["__vsprintf_chk"] = addr(&bi_vsprintf_chk);
  t["__sprintf_chk"] = addr(&bi_sprintf_chk);
  t["perror"] = addr(&bi_perror);
  t["vwarn"] = addr(&bi_vwarn);
  t["vwarnx"] = addr(&bi_vwarnx);
  t["warn"] = addr(&bi_warn);
  t["warnx"] = addr(&bi_warnx);
  t["verr"] = addr(&bi_verr);
  t["verrx"] = addr(&bi_verrx);
  t["err"] = addr(&bi_err);
  t["errx"] = addr(&bi_errx);
  t["error"] = addr(&bi_error);
  t["error_at_line"] = addr(&bi_error_at_line);
  // Their va_list forms, which bionic does not have: for the arm64 translation, that passes a
  // va_list in place of "..." (arm64.cpp). No C name can be one of these.
  t["error$va"] = addr(&bi_verror);
  t["error_at_line$va"] = addr(&bi_verror_at_line);
  t["error_message_count"] = &g_error_message_count;
  t["error_print_progname"] = &g_error_print_progname;
  t["error_one_per_line"] = &g_error_one_per_line;
}

}  // namespace aa::bionic
