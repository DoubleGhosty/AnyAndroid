#pragma once
// What libaaudio's functions take: the values of AAudio.h and the parameters of a builder, checked as
// AAudioStreamParameters.cpp and AAudioStreamOpenRequest.cpp do (frameworks/av/media/libaaudio,
// android-17.0.0_r1).
#include <cstdint>
#include <set>
#include <string>

#include "elf/elf_loader.h"  // AA_SYSV

namespace aa::bridge::aaudio {

enum Result : int32_t {
  kOk = 0,
  kErrorDisconnected = -899,
  kErrorIllegalArgument = -898,
  kErrorInternal = -896,
  kErrorInvalidState = -895,
  kErrorUnimplemented = -890,
  kErrorNull = -886,
  kErrorTimeout = -885,
  kErrorInvalidFormat = -883,
  kErrorOutOfRange = -882,
  kErrorNoService = -881,
  kErrorInvalidRate = -880,
};
enum State : int32_t {
  kUninitialized = 0,
  kOpen = 2,
  kStarting,
  kStarted,
  kPausing,
  kPaused,
  kFlushing,
  kFlushed,
  kStopping,
  kStopped,
  kClosing,
  kClosed,
  kDisconnected,
};
enum Format : int32_t { kInvalidFormat = -1, kUnspecifiedFormat = 0, kI16 = 1, kFloat = 2, kI24Packed = 3, kI32 = 4, kLastFormat = 12 /* OPUS */ };
enum Performance : int32_t { kPerformanceNone = 10, kPowerSaving = 11, kLowLatency = 12, kPowerSavingOffloaded = 13 };
enum Policy : int32_t { kPolicyUnspecified = 0, kPolicyNever = 1, kPolicyAuto = 2, kPolicyAlways = 3 };
constexpr int32_t kUnspecified = 0, kOutput = 0, kInput = 1, kExclusive = 0, kShared = 1, kSessionNone = -1;
constexpr uint32_t kChannelIndexBit = 0x80000000u, kStereoMask = 0x3;
constexpr size_t kMaxTagsSize = 256;  // AUDIO_ATTRIBUTES_TAGS_MAX_SIZE

struct Stream;
using DataCallback = int32_t AA_SYSV(Stream*, void* user_data, void* audio, int32_t frames);
using ErrorCallback = void AA_SYSV(Stream*, void* user_data, int32_t error);

// The parameters of a builder; those of an open stream are what it got.
struct Parameters {
  int32_t device_id = kUnspecified;
  int32_t sample_rate = kUnspecified;
  uint32_t channel_mask = kUnspecified;
  int32_t channels = kUnspecified;  // follows the mask
  int32_t format = kUnspecifiedFormat;
  int32_t sharing = kShared;
  int32_t direction = kOutput;
  int32_t capacity = kUnspecified;
  int32_t performance = kPerformanceNone;
  int32_t usage = kUnspecified, content = kUnspecified, spatialization = kUnspecified, preset = kUnspecified, capture = kUnspecified;
  bool spatialized = false;
  int32_t session = kSessionNone;
  int32_t privacy = -1;  // PRIVACY_SENSITIVE_DEFAULT
  std::set<std::string> tags;
  // One of the two; a partial one returns how many frames it gave.
  DataCallback* data_callback = nullptr;
  DataCallback* partial_callback = nullptr;
  void* data_context = nullptr;
  int32_t frames_per_callback = kUnspecified;
  ErrorCallback* error_callback = nullptr;
  void* error_context = nullptr;

  void set_channel_mask(uint32_t mask);
  void set_channel_count(int32_t count);
  bool has_callback() const { return data_callback || partial_callback; }
  Result validate() const;
};

const char* text_of_result(int32_t result);
const char* text_of_state(int32_t state);
// Whether the type of device (AAudio_DeviceType) exists in that direction.
bool known_device(int32_t device, int32_t direction);

// A log line of libaaudio (ANDROID_LOG_ERROR).
[[gnu::format(printf, 1, 2)]] void log_error(const char* format, ...);

}  // namespace aa::bridge::aaudio
