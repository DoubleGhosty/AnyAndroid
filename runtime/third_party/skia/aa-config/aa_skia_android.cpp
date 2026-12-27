// What Skia asks of Android's liblog: __android_log_assert for SK_ABORT (the message on stderr,
// then abort, as on Android), and Skia's own messages (SkDebugf, SkLog*), which SkLog_android.cpp
// writes to the logcat: here to the project's log, a whole line at a time.
#include <cstdarg>
#include <cstdio>
#include <cstdlib>
#include <string_view>

#include "android/log.h"
#include "common/log.h"
#include "include/private/base/SkLog.h"

extern "C" void __android_log_assert(const char* cond, const char* tag, const char* fmt, ...) {
  char message[2048];
  if (fmt) {
    va_list args;
    va_start(args, fmt);
    std::vsnprintf(message, sizeof message, fmt, args);
    va_end(args);
  } else {
    std::snprintf(message, sizeof message, "assertion échouée : %s", cond ? cond : "");
  }
  aa::log::print_error("%s: %s\n", tag ? tag : "skia", message);
  std::abort();
}

void SkLogVAList(SkLogPriority priority, const char format[], va_list args) {
  const bool serious = priority == SkLogPriority::kWarning || priority == SkLogPriority::kError ||
                       priority == SkLogPriority::kFatal;
  const aa::log::Level level = serious ? aa::log::Level::Warn : aa::log::Level::Debug;
  if (!aa::log::enabled(level)) return;
  char message[2048];
  std::vsnprintf(message, sizeof message, format, args);
  std::string_view text = message;
  while (!text.empty() && text.back() == '\n') text.remove_suffix(1);
  aa::log::write(level, "skia", text);
}
