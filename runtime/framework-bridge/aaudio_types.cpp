// The values of libaaudio: see aaudio_types.h.
#include "framework-bridge/aaudio_types.h"

#include <algorithm>
#include <bit>
#include <cstdarg>
#include <initializer_list>

#include "framework-bridge/opensles_track.h"

namespace aa::bridge::aaudio {

namespace {

// The bounds of system/aaudio/AAudio.h, read in libaaudio_internal_core.so of the Android 17 image.
constexpr int32_t kMaxChannels = 12, kMinRate = 8000, kMaxRate = 1600000;
constexpr int32_t kMaxFramesPerCallback = 1024 * 1024;

bool among(int32_t value, std::initializer_list<int32_t> values) { return std::find(values.begin(), values.end(), value) != values.end(); }

// The layouts AAUDIO_CHANNEL_* names for an output, then for an input.
constexpr uint32_t kOutputMasks[] = {
    0x1,      0x3,     0xB,     0x7,     0x103,   0xF,      // mono, stereo, 2.1, tri, tri back, 3.1
    0xC0003,  0xC000B, 0xC0007, 0xC000F,                    // 2.0.2, 2.1.2, 3.0.2, 3.1.2
    0x33,     0x603,   0x107,   0x37,                       // quad, quad side, surround, penta
    0x3F,     0x60F,   0xC003F, 0x2D03F,                    // 5.1, 5.1 side, 5.1.2, 5.1.4
    0x13F,    0x63F,   0xC063F, 0x2D63F,                    // 6.1, 7.1, 7.1.2, 7.1.4
    0x72F607, 0x302D63F, 0x30ED63F,                         // 13.0, 9.1.4, 9.1.6
};
constexpr uint32_t kInputMasks[] = {0x1, 0x3, 0x104, 0xC0003, 0xC000B, 0xC0007, 0xC000F, 0x3F};

}  // namespace

void Parameters::set_channel_mask(uint32_t mask) {
  channel_mask = mask;
  channels = std::popcount(mask & ~kChannelIndexBit);
}

void Parameters::set_channel_count(int32_t count) {
  // AAudioConvert_channelCountToMask: a count gives channels without a place.
  set_channel_mask(count < 0 || count > 30 ? 0xFFFFFFFFu : count == 0 ? kUnspecified : kChannelIndexBit | ((1u << count) - 1));
}

Result Parameters::validate() const {
  if (channels > kMaxChannels) return kErrorOutOfRange;
  if (device_id < 0) return kErrorOutOfRange;
  if (sharing != kExclusive && sharing != kShared) return kErrorIllegalArgument;
  if (format < kUnspecifiedFormat || format > kLastFormat) return kErrorInvalidFormat;
  if (sample_rate != kUnspecified && (sample_rate < kMinRate || sample_rate > kMaxRate)) return kErrorInvalidRate;
  if (capacity < 0) return kErrorOutOfRange;
  if (direction != kOutput && direction != kInput) return kErrorIllegalArgument;
  if (!among(usage, {0, 1, 2, 3, 4, 5, 6, 10, 11, 12, 13, 14, 16, 1000, 1001, 1002, 1003})) return kErrorIllegalArgument;
  if (content < 0 || content > 4) return kErrorIllegalArgument;
  if (spatialization < 0 || spatialization > 2) return kErrorIllegalArgument;
  if (!among(preset, {0, 1, 5, 6, 7, 9, 10, 1997, 1999})) return kErrorIllegalArgument;
  if (capture < 0 || capture > 3) return kErrorIllegalArgument;
  size_t length = tags.empty() ? 0 : tags.size() - 1;  // joined by a separator
  for (const std::string& tag : tags) length += tag.size();
  if (length >= kMaxTagsSize) return kErrorIllegalArgument;
  if (performance == kPowerSavingOffloaded) {
    if (direction != kOutput || format == kUnspecifiedFormat || sample_rate == 0 || channel_mask == kUnspecified) return kErrorIllegalArgument;
  } else if (performance < kPerformanceNone || performance > kLowLatency) {
    return kErrorIllegalArgument;
  }
  if (channel_mask & kChannelIndexBit) {
    // Only the first channels: AAUDIO_CHANNEL_INDEX_MASK_1 to _24.
    const uint32_t indices = channel_mask & ~kChannelIndexBit;
    if (indices == 0 || (indices & (indices + 1)) != 0) return kErrorIllegalArgument;
  } else if (channel_mask != kUnspecified) {
    const bool named = direction == kInput ? std::find(std::begin(kInputMasks), std::end(kInputMasks), channel_mask) != std::end(kInputMasks)
                                           : std::find(std::begin(kOutputMasks), std::end(kOutputMasks), channel_mask) != std::end(kOutputMasks);
    if (!named) return kErrorIllegalArgument;
  }
  if (frames_per_callback != kUnspecified && (frames_per_callback <= 0 || frames_per_callback > kMaxFramesPerCallback)) {
    log_error("framesPerDataCallback out of range = %d", frames_per_callback);
    return kErrorOutOfRange;
  }
  return kOk;
}

const char* text_of_result(int32_t result) {
  switch (result) {
    case 0: return "AAUDIO_OK";
    case -899: return "AAUDIO_ERROR_DISCONNECTED";
    case -898: return "AAUDIO_ERROR_ILLEGAL_ARGUMENT";
    case -896: return "AAUDIO_ERROR_INTERNAL";
    case -895: return "AAUDIO_ERROR_INVALID_STATE";
    case -892: return "AAUDIO_ERROR_INVALID_HANDLE";
    case -890: return "AAUDIO_ERROR_UNIMPLEMENTED";
    case -889: return "AAUDIO_ERROR_UNAVAILABLE";
    case -888: return "AAUDIO_ERROR_NO_FREE_HANDLES";
    case -887: return "AAUDIO_ERROR_NO_MEMORY";
    case -886: return "AAUDIO_ERROR_NULL";
    case -885: return "AAUDIO_ERROR_TIMEOUT";
    case -884: return "AAUDIO_ERROR_WOULD_BLOCK";
    case -883: return "AAUDIO_ERROR_INVALID_FORMAT";
    case -882: return "AAUDIO_ERROR_OUT_OF_RANGE";
    case -881: return "AAUDIO_ERROR_NO_SERVICE";
    case -880: return "AAUDIO_ERROR_INVALID_RATE";
    default: return "Unrecognized";
  }
}

const char* text_of_state(int32_t state) {
  static constexpr const char* kNames[] = {
      "AAUDIO_STREAM_STATE_UNINITIALIZED", "AAUDIO_STREAM_STATE_UNKNOWN",  "AAUDIO_STREAM_STATE_OPEN",     "AAUDIO_STREAM_STATE_STARTING",
      "AAUDIO_STREAM_STATE_STARTED",       "AAUDIO_STREAM_STATE_PAUSING",  "AAUDIO_STREAM_STATE_PAUSED",   "AAUDIO_STREAM_STATE_FLUSHING",
      "AAUDIO_STREAM_STATE_FLUSHED",       "AAUDIO_STREAM_STATE_STOPPING", "AAUDIO_STREAM_STATE_STOPPED",  "AAUDIO_STREAM_STATE_CLOSING",
      "AAUDIO_STREAM_STATE_CLOSED",        "AAUDIO_STREAM_STATE_DISCONNECTED"};
  return state >= 0 && state < int32_t(std::size(kNames)) ? kNames[state] : "Unrecognized";
}

bool known_device(int32_t device, int32_t direction) {
  if (device < 1 || device > 34 || device == 28) return false;
  if (direction == kOutput) return !among(device, {15, 16, 17, 34});
  return !among(device, {1, 2, 4, 14, 19, 23, 24, 27, 30});
}

void log_error(const char* format, ...) {
  va_list args;
  va_start(args, format);
  audio::log_native(6, "AAudio", format, args);
  va_end(args);
}

}  // namespace aa::bridge::aaudio
