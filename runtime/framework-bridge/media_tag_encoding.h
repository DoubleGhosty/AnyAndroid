#pragma once
// The encoding of a sound file's tags, after CharacterEncodingDetector.cpp (media/libmedia) of
// android-17.0.0_r1: ID3's "ISO-8859-1" and the like hold whatever the machine that wrote them used
// (Windows-1251, Shift_JIS, GBK...). ICU guesses from all the tags together, and AOSP weighs its guesses by
// the characters they give.
//
// ICU is the one Windows ships (icu.dll, Windows 10 1903 and later): its version is not the device's, so a
// text with little to go by may be taken otherwise. Without it, what is valid UTF-8 stays, and the rest is ISO-8859-1.
//
// Not done: the Thai encoding tried for a device in Thai (persist.sys.locale).
#include <string>
#include <utility>
#include <vector>

namespace aa::bridge::media {

// Names as MediaMetadataRetriever gives them ("artist", "title"...) and values, turned into UTF-8. A tag
// left without a character goes; one that cannot be read is "???".
using Tags = std::vector<std::pair<std::string, std::string>>;
void detect_and_convert(Tags& tags);

}  // namespace aa::bridge::media
