// liblog (android/log.h) after system/logging/liblog/logger_write.cpp and properties.cpp at android-17.0.0_r1: a line
// that is loggable (its log.tag properties, the minimum priority, else VERBOSE; -EPERM below) goes to the logger the
// application has set, or to the attached sink in place of logd, and the call returns 1. A line of Java
// (android.util.Log) follows the same rule but does not go through the application's logger.

#include <windows.h>

#include <algorithm>
#include <atomic>
#include <cctype>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <functional>
#include <optional>
#include <string>
#include <string_view>
#include <utility>

#include "bionic/internal.h"
#include "common/log.h"

namespace aa::bionic {

namespace {

constexpr size_t kLogBufSize = 1024;        // LOG_BUF_SIZE: a formatted message, its terminator included
constexpr size_t kLoggerEntryPayload = 4068;  // LOGGER_ENTRY_MAX_PAYLOAD: priority, tag and message in logd
constexpr int kLogDefault = 1, kLogVerbose = 2, kLogFatal = 7, kLogSilent = 8;  // android_LogPriority
// log_id_t values liblog accepts (main, radio, system, crash; LOG_ID_DEFAULT is 0x7FFFFFFF).
constexpr int kLogIdMain = 0, kLogIdRadio = 1, kLogIdSystem = 3, kLogIdCrash = 4, kLogIdDefault = 0x7fffffff;

void sink(int priority, std::string_view tag, std::string_view message) {
  message = message.substr(0, kLoggerEntryPayload - std::min(kLoggerEntryPayload, tag.size() + 2));
  if (process().log) {
    process().log(priority, tag, message);
    return;
  }
  static const char levels[] = "??VDIWEFS";
  char level = priority >= 0 && priority < 9 ? levels[priority] : '?';
  aa::log::print_error("%c/%.*s: %.*s\n", level, int(tag.size()), tag.data(), int(message.size()), message.data());
}

struct LogMessage {  // __android_log_message
  size_t struct_size;
  int32_t buffer_id;
  int32_t priority;
  const char* tag;
  const char* file;
  uint32_t line;
  const char* message;
};
using LogFn = void(AA_SYSV*)(const LogMessage*);
using AbortFn = void(AA_SYSV*)(const char*);

// The tag of the lines that have none: the program's name, until zygote or the application names another.
std::string& default_tag() {
  static std::string tag = program_name();
  return tag;
}
void AA_SYSV bi_log_set_default_tag(const char* tag) { default_tag().assign(tag, strnlen(tag, kLoggerEntryPayload)); }

std::atomic<int32_t> g_minimum_priority{kLogDefault};
int32_t AA_SYSV bi_log_set_minimum_priority(int32_t priority) { return g_minimum_priority.exchange(priority); }
int32_t AA_SYSV bi_log_get_minimum_priority() { return g_minimum_priority.load(); }

int AA_SYSV bi_log_is_loggable_len(int priority, const char* tag, size_t size, int default_priority) {
  return log_is_loggable(priority, tag ? std::string_view(tag, size) : std::string_view(), default_priority, property_value);
}
int AA_SYSV bi_log_is_loggable(int priority, const char* tag, int default_priority) {
  return bi_log_is_loggable_len(priority, tag, tag ? std::strlen(tag) : 0, default_priority);
}

// The time to record (API 37) is not used: the lines written here carry none.
void AA_SYSV bi_log_logd_logger_with_timestamp(const LogMessage* m, const int64_t*) { sink(m->priority, m->tag, m->message); }
void AA_SYSV bi_log_logd_logger(const LogMessage* m) { bi_log_logd_logger_with_timestamp(m, nullptr); }
void AA_SYSV bi_log_stderr_logger(const LogMessage* m) {
  FILETIME now;
  GetSystemTimePreciseAsFileTime(&now);
  const uint64_t since_1601 = uint64_t(now.dwHighDateTime) << 32 | now.dwLowDateTime;  // of 100 ns
  const int64_t seconds = int64_t(since_1601 / 10000000) - 11644473600;
  Tm local{};
  reinterpret_cast<Tm*(AA_SYSV*)(const int64_t*, Tm*)>(lookup("localtime_r"))(&seconds, &local);
  const std::string date = format_date("%m-%d %H:%M:%S", local);
  const char level = "XXVDIWEF"[std::clamp(m->priority > kLogSilent ? kLogFatal : m->priority, 0, kLogFatal)];
  std::string place;
  if (m->file) place = std::string(m->file) + ":" + std::to_string(m->line) + " ";
  aa::log::print_error("%s.%03d %5lu %5lu %c %-8s: %s%s\n", date.c_str(), int(since_1601 / 10000 % 1000), GetCurrentProcessId(),
                       GetCurrentThreadId(), level, m->tag ? m->tag : " nullptr", place.c_str(), m->message);
}
std::atomic<LogFn> g_logger{&bi_log_logd_logger};
void AA_SYSV bi_log_set_logger(LogFn logger) { g_logger.store(logger); }

void AA_SYSV bi_log_write_log_message(LogMessage* m) {
  if (m->buffer_id != kLogIdDefault && m->buffer_id != kLogIdMain && m->buffer_id != kLogIdSystem &&
      m->buffer_id != kLogIdRadio && m->buffer_id != kLogIdCrash) {
    return;
  }
  const int saved = error_number();
  if (!m->tag) m->tag = default_tag().c_str();
  if (m->priority == kLogFatal) set_abort_message(m->message);
  g_logger.load()(m);
  error_number() = saved;
}

int AA_SYSV bi_log_buf_write(int log_id, int priority, const char* tag, const char* text) {
  if (!bi_log_is_loggable(priority, tag, kLogVerbose)) return -kEPERM;
  LogMessage m{sizeof(LogMessage), log_id, priority, tag, nullptr, 0, text ? text : ""};
  bi_log_write_log_message(&m);
  return 1;
}
int AA_SYSV bi_log_write(int priority, const char* tag, const char* text) {
  return bi_log_buf_write(kLogIdMain, priority, tag, text);
}
std::string log_text(const char* fmt, SysvVaList* ap) {
  std::string text = format(fmt, ap);
  if (text.size() >= kLogBufSize) text.resize(kLogBufSize - 1);
  return text;
}
int AA_SYSV bi_log_vprint(int priority, const char* tag, const char* fmt, SysvVaList* ap) {
  return bi_log_buf_write(kLogIdMain, priority, tag, log_text(fmt, ap).c_str());
}
int AA_SYSV bi_log_print(int priority, const char* tag, const char* fmt, ...) {
  AA_SYSV_VA_START(ap, fmt);
  std::string text = log_text(fmt, AA_SYSV_VA_PTR(ap));
  AA_SYSV_VA_END(ap);
  return bi_log_buf_write(kLogIdMain, priority, tag, text.c_str());
}
int AA_SYSV bi_log_buf_print(int log_id, int priority, const char* tag, const char* fmt, ...) {
  AA_SYSV_VA_START(ap, fmt);
  std::string text = log_text(fmt, AA_SYSV_VA_PTR(ap));
  AA_SYSV_VA_END(ap);
  return bi_log_buf_write(log_id, priority, tag, text.c_str());
}

[[noreturn]] void abort_process() {
  reinterpret_cast<void(AA_SYSV*)()>(lookup("abort"))();
  __builtin_unreachable();
}
void AA_SYSV bi_log_default_aborter(const char* message) {
  set_abort_message(message);
  abort_process();
}
std::atomic<AbortFn> g_aborter{&bi_log_default_aborter};
void AA_SYSV bi_log_set_aborter(AbortFn aborter) { g_aborter.store(aborter); }
void AA_SYSV bi_log_call_aborter(const char* message) { g_aborter.load()(message); }

[[noreturn]] void AA_SYSV bi_log_assert(const char* cond, const char* tag, const char* fmt, ...) {
  std::string text;
  if (fmt) {
    AA_SYSV_VA_START(ap, fmt);
    text = log_text(fmt, AA_SYSV_VA_PTR(ap));
    AA_SYSV_VA_END(ap);
  } else if (cond) {  // the condition is not a format: it may hold a '%'
    text = (std::string("Assertion failed: ") + cond).substr(0, kLogBufSize - 1);
  } else {
    text = "Unspecified assertion failed";
  }
  aa::log::print_error("%s\n", text.c_str());
  bi_log_write(kLogFatal, tag, text.c_str());
  bi_log_call_aborter(text.c_str());
  abort_process();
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
    aa::log::print_error("%s: %s%s", tag, line.c_str(), newline ? "" : "\n");
  }
}
void AA_SYSV bi_syslog(int priority, const char* fmt, ...) {
  AA_SYSV_VA_START(ap, fmt);
  bi_vsyslog(priority, fmt, AA_SYSV_VA_PTR(ap));
  AA_SYSV_VA_END(ap);
}

// libandroid's ATrace (NDK trace.h): no atrace session ever records this process, as when
// tracing is off on a phone (ATrace_isEnabled false, the sections cost nothing).
bool AA_SYSV bi_atrace_is_enabled() { return false; }
void AA_SYSV bi_atrace_begin_section(const char*) {}
void AA_SYSV bi_atrace_end_section() {}
void AA_SYSV bi_atrace_async_section(const char*, int32_t) {}
void AA_SYSV bi_atrace_set_counter(const char*, int64_t) {}

// --- libstatssocket (stats/stats_event.h): no statsd here, the events are built and dropped.
struct StatsEvent {
  uint32_t atom_id = 0;
};
StatsEvent* AA_SYSV bi_stats_event_obtain() { return new StatsEvent; }
void AA_SYSV bi_stats_event_release(StatsEvent* e) { delete e; }
void AA_SYSV bi_stats_event_set_atom_id(StatsEvent* e, uint32_t id) {
  if (e) e->atom_id = id;
}
void AA_SYSV bi_stats_event_ignore() {}
int AA_SYSV bi_stats_event_write(StatsEvent*) { return 0; }

}  // namespace

void shim_log(int priority, const char* tag, std::string message) { sink(priority, tag, message); }
[[noreturn]] void log_fatal(const char* tag, const std::string& message) { bi_log_assert(nullptr, tag, "%s", message.c_str()); }

void forget_loggers() {
  g_logger.store(&bi_log_logd_logger);
  g_aborter.store(&bi_log_default_aborter);
  g_minimum_priority.store(kLogDefault);
}

void set_default_log_tag(const std::string& tag) { bi_log_set_default_tag(tag.c_str()); }

bool log_is_loggable(int priority, std::string_view tag, int default_priority,
                     const std::function<std::optional<std::string>(const std::string&)>& property) {
  // __android_log_level: the first letter of the first property that is set, the tag's then everyone's; the latter
  // decide when it is none of the priorities.
  const auto level = [&](const std::string& name) {
    std::string value;
    for (const char* prefix : {"persist.log.tag", "log.tag"}) {
      if (value.empty()) value = property(prefix + name).value_or("");
    }
    for (char& c : value) c = char(std::toupper(static_cast<unsigned char>(c)));
    if (value == "FALSE") return kLogSilent;
    if (value.empty() || value == "TRUE") return -1;
    const size_t at = std::string_view("VDIWEFS").find(value[0] == 'A' ? 'F' : value[0]);
    return at == std::string_view::npos ? -1 : kLogVerbose + int(at);
  };
  int minimum = level("." + (tag.empty() ? default_tag() : std::string(tag)));
  if (minimum < 0) minimum = level("");
  const int32_t of_process = g_minimum_priority.load();
  if (of_process != kLogDefault) minimum = minimum < 0 ? of_process : std::min(minimum, int(of_process));
  return priority >= (minimum < 0 ? default_priority : minimum);
}

void add_log(Table& t) {
  t["__android_log_write_log_message"] = addr(&bi_log_write_log_message);
  t["__android_log_logd_logger"] = addr(&bi_log_logd_logger);
  t["__android_log_logd_logger_with_timestamp"] = addr(&bi_log_logd_logger_with_timestamp);
  t["__android_log_stderr_logger"] = addr(&bi_log_stderr_logger);
  t["__android_log_set_logger"] = addr(&bi_log_set_logger);
  t["__android_log_default_aborter"] = addr(&bi_log_default_aborter);
  t["__android_log_set_aborter"] = addr(&bi_log_set_aborter);
  t["__android_log_call_aborter"] = addr(&bi_log_call_aborter);
  t["__android_log_set_minimum_priority"] = addr(&bi_log_set_minimum_priority);
  t["__android_log_get_minimum_priority"] = addr(&bi_log_get_minimum_priority);
  t["__android_log_set_default_tag"] = addr(&bi_log_set_default_tag);
  t["AStatsEvent_obtain"] = addr(&bi_stats_event_obtain);
  t["AStatsEvent_release"] = addr(&bi_stats_event_release);
  t["AStatsEvent_setAtomId"] = addr(&bi_stats_event_set_atom_id);
  t["AStatsEvent_write"] = addr(&bi_stats_event_write);
  for (const char* ignored : {"AStatsEvent_writeInt32", "AStatsEvent_writeInt64", "AStatsEvent_writeFloat",
                              "AStatsEvent_writeBool", "AStatsEvent_writeString", "AStatsEvent_writeByteArray",
                              "AStatsEvent_addBoolAnnotation", "AStatsEvent_addInt32Annotation", "AStatsEvent_build"}) {
    t[ignored] = addr(&bi_stats_event_ignore);
  }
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
