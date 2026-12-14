// liblog (android/log.h) after system/logging/liblog/logger_write.cpp at android-17.0.0_r1:
// a message is formatted into LOG_BUF_SIZE (1024) bytes, written to the attached sink with its
// priority and tag (the default tag is the process's, here "AnyAndroid"), and the call returns 1.
// Without log.tag properties nor a minimum priority, a priority is loggable when it reaches the
// caller's default (VERBOSE for the write functions: -EPERM below it, as liblog).
// __android_log_assert writes the message to stderr then aborts with it.

#include <cstdio>

#include "bionic/internal.h"

namespace aa::bionic {

namespace {

constexpr size_t kLogBufSize = 1024;
constexpr int kLogFatal = 7;
// log_id_t values liblog accepts (main, radio, system, crash; LOG_ID_DEFAULT is 0x7FFFFFFF).
constexpr int kLogIdMain = 0, kLogIdRadio = 1, kLogIdSystem = 3, kLogIdCrash = 4, kLogIdDefault = 0x7fffffff;

void sink(int priority, const char* tag, std::string message) {
  if (message.size() >= kLogBufSize) message.resize(kLogBufSize - 1);
  std::string_view t = tag ? tag : "AnyAndroid";
  if (process().log) {
    process().log(priority, t, message);
    return;
  }
  static const char levels[] = "??VDIWEFS";
  char level = priority >= 0 && priority < 9 ? levels[priority] : '?';
  std::fprintf(stderr, "%c/%.*s: %s\n", level, int(t.size()), t.data(), message.c_str());
  std::fflush(stderr);
}

constexpr int kLogVerbose = 2;

int AA_SYSV bi_log_buf_write(int log_id, int priority, const char* tag, const char* text) {
  if (priority < kLogVerbose) return -kEPERM;
  int saved = error_number();
  if (log_id == kLogIdMain || log_id == kLogIdRadio || log_id == kLogIdSystem || log_id == kLogIdCrash ||
      log_id == kLogIdDefault) {
    sink(priority, tag, text ? text : "");
  }
  error_number() = saved;
  return 1;
}
int AA_SYSV bi_log_write(int priority, const char* tag, const char* text) {
  return bi_log_buf_write(kLogIdMain, priority, tag, text);
}
int AA_SYSV bi_log_vprint(int priority, const char* tag, const char* fmt, SysvVaList* ap) {
  return bi_log_buf_write(kLogIdMain, priority, tag, format(fmt, ap).c_str());
}
int AA_SYSV bi_log_print(int priority, const char* tag, const char* fmt, ...) {
  AA_SYSV_VA_START(ap, fmt);
  std::string text = format(fmt, AA_SYSV_VA_PTR(ap));
  AA_SYSV_VA_END(ap);
  return bi_log_buf_write(kLogIdMain, priority, tag, text.c_str());
}
int AA_SYSV bi_log_buf_print(int log_id, int priority, const char* tag, const char* fmt, ...) {
  AA_SYSV_VA_START(ap, fmt);
  std::string text = format(fmt, AA_SYSV_VA_PTR(ap));
  AA_SYSV_VA_END(ap);
  return bi_log_buf_write(log_id, priority, tag, text.c_str());
}

[[noreturn]] void AA_SYSV bi_log_assert(const char* cond, const char* tag, const char* fmt, ...) {
  std::string text;
  if (fmt) {
    AA_SYSV_VA_START(ap, fmt);
    text = format(fmt, AA_SYSV_VA_PTR(ap));
    AA_SYSV_VA_END(ap);
  } else if (cond) {  // the condition is not a format: it may hold a '%'
    text = std::string("Assertion failed: ") + cond;
  } else {
    text = "Unspecified assertion failed";
  }
  if (text.size() >= kLogBufSize) text.resize(kLogBufSize - 1);
  std::fprintf(stderr, "%s\n", text.c_str());
  std::fflush(stderr);
  sink(kLogFatal, tag, text);
  fatal(text);
}

// syslog (bionic's syslog.cpp): to the log, with the tag of openlog (else the program name) and
// the Android priority of the syslog one; LOG_PERROR also writes "tag: message" to stderr.
const char* g_syslog_tag = nullptr;
int g_syslog_options = 0, g_syslog_mask = 0xff;
constexpr int kLogPerror = 0x20, kLogPrimask = 7, kLogErr = 3, kLogWarning = 4, kLogInfo = 6;
void AA_SYSV bi_openlog(const char* tag, int options, int) {
  g_syslog_tag = tag;
  g_syslog_options = options;
}
void AA_SYSV bi_closelog() {
  g_syslog_tag = nullptr;
  g_syslog_options = 0;
}
int AA_SYSV bi_setlogmask(int mask) {
  int old = g_syslog_mask;
  if (mask) g_syslog_mask = mask;
  return old;
}
void AA_SYSV bi_vsyslog(int priority, const char* fmt, SysvVaList* ap) {
  if ((g_syslog_mask & (1 << (priority & kLogPrimask))) == 0) return;
  const char* tag = g_syslog_tag ? g_syslog_tag : "app_process64";
  priority &= kLogPrimask;
  int android = priority <= kLogErr ? 6 : priority == kLogWarning ? 5 : priority <= kLogInfo ? 4 : 3;
  std::string line = format(fmt, ap);
  if (line.size() > 1023) line.resize(1023);
  sink(android, tag, line);
  if (g_syslog_options & kLogPerror) {
    bool newline = !line.empty() && line.back() == '\n';
    std::fprintf(stderr, "%s: %s%s", tag, line.c_str(), newline ? "" : "\n");
  }
}
void AA_SYSV bi_syslog(int priority, const char* fmt, ...) {
  AA_SYSV_VA_START(ap, fmt);
  bi_vsyslog(priority, fmt, AA_SYSV_VA_PTR(ap));
  AA_SYSV_VA_END(ap);
}

int AA_SYSV bi_log_is_loggable(int priority, const char*, int default_priority) { return priority >= default_priority; }
int AA_SYSV bi_log_is_loggable_len(int priority, const char*, size_t, int default_priority) {
  return priority >= default_priority;
}

// libandroid's ATrace (NDK trace.h): no atrace session ever records this process, as when
// tracing is off on a phone (ATrace_isEnabled false, the sections cost nothing).
bool AA_SYSV bi_atrace_is_enabled() { return false; }
void AA_SYSV bi_atrace_begin_section(const char*) {}
void AA_SYSV bi_atrace_end_section() {}
void AA_SYSV bi_atrace_async_section(const char*, int32_t) {}
void AA_SYSV bi_atrace_set_counter(const char*, int64_t) {}

}  // namespace

void add_log(Table& t) {
  t["ATrace_isEnabled"] = addr(&bi_atrace_is_enabled);
  t["ATrace_beginSection"] = addr(&bi_atrace_begin_section);
  t["ATrace_endSection"] = addr(&bi_atrace_end_section);
  t["ATrace_beginAsyncSection"] = addr(&bi_atrace_async_section);
  t["ATrace_endAsyncSection"] = addr(&bi_atrace_async_section);
  t["ATrace_setCounter"] = addr(&bi_atrace_set_counter);
  t["__android_log_write"] = addr(&bi_log_write);
  t["openlog"] = addr(&bi_openlog);
  t["closelog"] = addr(&bi_closelog);
  t["setlogmask"] = addr(&bi_setlogmask);
  t["syslog"] = addr(&bi_syslog);
  t["vsyslog"] = addr(&bi_vsyslog);
  t["__android_log_buf_write"] = addr(&bi_log_buf_write);
  t["__android_log_print"] = addr(&bi_log_print);
  t["__android_log_buf_print"] = addr(&bi_log_buf_print);
  t["__android_log_vprint"] = addr(&bi_log_vprint);
  t["__android_log_assert"] = addr(&bi_log_assert);
  t["__android_log_is_loggable"] = addr(&bi_log_is_loggable);
  t["__android_log_is_loggable_len"] = addr(&bi_log_is_loggable_len);
}

}  // namespace aa::bionic
