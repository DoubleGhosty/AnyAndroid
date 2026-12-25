#pragma once
// What Android's settings take from the Windows user: the language and the time zone.

#include <string>

namespace aa {

// The language Windows is shown in ("fr-FR", a BCP 47 tag), else that of the regional format, else
// "en-US".
std::string windows_locale();

// The time zone of this computer as an id of the tz database ("Europe/Paris"), for the user's
// country; "GMT" when Windows has none for it.
std::string windows_time_zone();
// The same for a Windows zone ("Romance Standard Time") and a country ("FR", or "001" for the
// world): "" when unknown.
std::string tz_id_of_windows_zone(const wchar_t* key, const std::string& country);

}  // namespace aa
