#pragma once

// Parts of libandroid.so for native code, by name (platform_symbol): the fonts of the system and the small families
// over its services.

#include <cstdint>
#include <cstdlib>
#include <functional>
#include <optional>
#include <string>
#include <string_view>
#include <unordered_map>
#include <utility>
#include <vector>

#include "bionic/bionic.h"
#include "elf/elf_loader.h"  // AA_SYSV

namespace aa::rt {
class Runtime;
}

namespace aa::bridge {

// AFont, AFontMatcher, ASystemFontIterator (native_fonts.cpp); null for any other name.
void* font_symbol(std::string_view name);
// ADisplayLuts, ANativeService, ANpuManager, ANpuBuffer, AObbScanner, AObbInfo (native_families.cpp).
void* family_symbol(std::string_view name);
// AActivityManager, ADynamicInstrumentationManager, APermissionManager, ASharedMemory_dupFromJava,
// AStorageManager (native_services.cpp).
void* service_symbol(std::string_view name);
// ASurfaceControl, ASurfaceTransaction, ASurfaceTransactionStats (native_surface_control.cpp).
void* surface_control_symbol(std::string_view name);
// ASensorManager, ASensorEventQueue, ASensor (native_sensors.cpp).
void* sensor_symbol(std::string_view name);
// AFileDescriptor, and JNI_GetCreatedJavaVMs and the like: libnativehelper (native_helper.cpp).
void* helper_symbol(std::string_view name);

// `work` under the lock of the runtime whose native code this is, from any thread (native_libraries.cpp). False without
// a runtime, where these functions answer as when the framework or its service is not there, and when it ended with an
// exception, none of which crosses the native frames that called us.
bool with_native_runtime(const std::function<void(rt::Runtime&)>& work);

// A font as system_fonts.cpp's AFont describes it.
struct NativeFont {
  std::string path;
  std::optional<std::string> locale;
  uint16_t weight = 400;
  bool italic = false;
  uint32_t index = 0;  // in a collection
  std::vector<std::pair<uint32_t, float>> axes;
  bool operator==(const NativeFont&) const = default;
};
// minikin's SystemFonts (framework_fonts.cpp), under the runtime's lock: the fonts of the font map, each once, in the
// order of their registration; the font for the start of `text` in a family (the default one for an unknown name),
// with where its run ends. No font when the framework has registered none.
std::vector<NativeFont> native_system_fonts(rt::Runtime& rt);
struct FontQuery {
  std::string family, locales;
  uint16_t weight = 400;
  bool italic = false;
  bool compact = false;
  std::u16string_view text;
};
std::optional<NativeFont> match_native_font(rt::Runtime& rt, const FontQuery& query, uint32_t& run_end);

// ObbFile (native_families.cpp): the footer of an OBB, null with the reason in the log.
struct ObbFile {
  std::string package;
  int32_t version = -1, flags = 0;
};
std::optional<ObbFile> read_obb(const char* path);

using NativeSymbols = std::unordered_map<std::string_view, void*>;
template <typename Fn>
void* native_address(Fn* fn) {
  return reinterpret_cast<void*>(fn);
}
inline void* native_symbol(const NativeSymbols& symbols, std::string_view name) {
  const auto it = symbols.find(name);
  return it == symbols.end() ? nullptr : it->second;
}

// A function of the shims.
template <typename Fn>
Fn* shim_function(const char* name) {
  return reinterpret_cast<Fn*>(bionic::lookup(name));
}
enum : int { kLogDebug = 3, kLogInfo = 4, kLogWarn = 5, kLogError = 6 };  // ANDROID_LOG_*
inline void native_log(int priority, const char* tag, const std::string& message) {
  shim_function<int AA_SYSV(int, const char*, const char*)>("__android_log_write")(priority, tag, message.c_str());
}
// LOG_ALWAYS_FATAL.
[[noreturn]] inline void native_fatal(const char* tag, const std::string& message) {
  shim_function<void AA_SYSV(const char*, const char*, const char*, ...)>("__android_log_assert")(nullptr, tag, "%s", message.c_str());
  std::abort();
}

}  // namespace aa::bridge
