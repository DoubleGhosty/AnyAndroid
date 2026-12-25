#include "common/user_settings.h"

#include <windows.h>

#include <algorithm>
#include <cstdint>
#include <cstdlib>
#include <iterator>

#include "common/text.h"

namespace aa {

std::string windows_locale() {
  ULONG count = 0;
  wchar_t languages[1024] = {};  // names that each end with a NUL, the preferred one first
  ULONG size = ULONG(std::size(languages));
  if (GetUserPreferredUILanguages(MUI_LANGUAGE_NAME, &count, languages, &size) && count) return text::from_wide(languages);
  wchar_t name[LOCALE_NAME_MAX_LENGTH] = {};
  if (GetUserDefaultLocaleName(name, LOCALE_NAME_MAX_LENGTH) <= 1) return "en-US";
  // "de-DE_phoneb": a sort order, which is not part of a language tag.
  *std::find(name, std::end(name), L'_') = 0;
  return text::from_wide(name);
}

std::string tz_id_of_windows_zone(const wchar_t* key, const std::string& country) {
  // ICU, which Windows carries since version 1903 with CLDR's table of its zones.
  using Convert = int32_t (*)(const char16_t* windows_id, int32_t length, const char* region, char16_t* id, int32_t capacity,
                              int* status);
  static const Convert convert = [] {
    const HMODULE icu = LoadLibraryExW(L"icu.dll", nullptr, LOAD_LIBRARY_SEARCH_SYSTEM32);
    return icu ? reinterpret_cast<Convert>(reinterpret_cast<void*>(GetProcAddress(icu, "ucal_getTimeZoneIDForWindowsID"))) : nullptr;
  }();
  if (!convert) return {};
  char16_t id[128];
  int status = 0;
  const int32_t n = convert(reinterpret_cast<const char16_t*>(key), -1, country.c_str(), id, int32_t(std::size(id)), &status);
  if (status > 0 || n <= 0 || n >= int32_t(std::size(id))) return {};
  return text::utf16_to_utf8(std::u16string(id, size_t(n)));
}

std::string windows_time_zone() {
  DYNAMIC_TIME_ZONE_INFORMATION zone{};
  if (GetDynamicTimeZoneInformation(&zone) == TIME_ZONE_ID_INVALID) return "GMT";
  if (zone.DynamicDaylightTimeDisabled && zone.Bias % 60 == 0) {
    // "Adjust for daylight saving time automatically" is off: standard time all year. The signs of
    // the Etc zones are POSIX's, like Bias: Etc/GMT-1 is an hour ahead.
    const long hours = zone.Bias / 60;
    return hours == 0 ? "Etc/GMT" : "Etc/GMT" + std::string(hours > 0 ? "+" : "-") + std::to_string(std::abs(hours));
  }
  wchar_t country[LOCALE_NAME_MAX_LENGTH] = {};
  if (GetUserDefaultGeoName(country, int(std::size(country))) <= 1) country[0] = 0;
  const std::string id = tz_id_of_windows_zone(zone.TimeZoneKeyName, *country ? text::from_wide(country) : "001");
  return id.empty() ? "GMT" : id;
}

}  // namespace aa
