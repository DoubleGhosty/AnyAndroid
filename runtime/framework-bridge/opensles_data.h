#pragma once
// Where a player or a recorder of libOpenSLES takes its data and where it puts it: SLDataSource, SLDataSink, their
// locators and formats, checked as data.cpp and channels.cpp of frameworks/wilhelm do (android-17.0.0_r1).
#include <cstdint>
#include <memory>

#include "elf/elf_loader.h"  // AA_SYSV
#include "framework-bridge/audio_flinger.h"
#include "framework-bridge/opensles_objects.h"

namespace aa::bridge::sles {

// SL_DATALOCATOR_*, SL_DATAFORMAT_*.
enum Locator : uint32_t {
  kNoLocator = 0,
  kUri = 1,
  kAddress = 2,
  kIoDevice = 3,
  kOutputMix = 4,
  kBufferQueue = 6,
  kMidiBufferQueue = 7,
  kAndroidFd = 0x800007BC,
  kAndroidSimpleBufferQueue = 0x800007BD,
  kAndroidBufferQueue = 0x800007BE,
};
// Which locators a place takes (DATALOCATOR_MASK_*).
enum LocatorMask : uint32_t {
  kMayBeUri = 1,
  kMayBeAddress = 2,
  kMayBeIoDevice = 4,
  kMayBeOutputMix = 8,
  kMayBeBufferQueue = 0x10,
  kMayBeAndroidFd = 0x20,
  kMayBeAndroidSimpleBufferQueue = 0x40,
  kMayBeAndroidBufferQueue = 0x80,
};
enum FormatType : uint32_t { kNoFormat = 0, kMime = 1, kPcm = 2, kPcmEx = 4 };
constexpr uint32_t kSigned = 1, kUnsigned = 2, kFloat = 3;  // SL_ANDROID_PCM_REPRESENTATION_*
constexpr uint32_t kBigEndian = 1, kLittleEndian = 2;
constexpr uint32_t kAudioInput = 1, kLedArray = 2, kVibra = 3;  // SL_IODEVICE_*
constexpr uint32_t kTimeUnknown = 0xFFFFFFFFu;

struct PcmFormat {
  uint32_t type, channels, rate_mhz, bits, container, mask, endianness, representation;
};
struct QueueLocator {
  uint32_t type, buffers;
};
struct PointerLocator {  // SLDataLocator_URI, SLDataLocator_OutputMix
  uint32_t type;
  const void* pointer;
};
struct DeviceLocator {  // SLDataLocator_IODevice
  uint32_t type, device_type, device_id;
  const void* device;
};
struct AddressLocator {
  uint32_t type;
  const void* address;
  uint32_t length;
};

using QueueCallback = void AA_SYSV(const Itf*, void* context);
using EventCallback = void AA_SYSV(const Itf*, void* context, uint32_t event);

// ANDROID_PERFORMANCE_MODE_*, by SL_ANDROID_PERFORMANCE_*'s values.
enum PerformanceMode : uint32_t { kNone = 0, kLatency = 1, kLatencyEffects = 2, kPowerSaving = 3 };

// SLBufferQueueState.
struct QueueState {
  uint32_t count, index;
};

// The type a locator or a format starts with; 0 for NULL.
uint32_t type_of(const void* data);
// checkDataLocator, `allowed` being LocatorMask's; an output mix is counted in `mix`.
uint32_t check_locator(const char* name, const void* locator, uint32_t allowed, std::shared_ptr<Object>* mix);
// checkDataFormat: PCM when it is allowed, else MIME. The channels of a PCM format that does not place them are placed
// as for an output, or as for an input.
uint32_t check_format(const char* name, const void* format, bool output, bool pcm_allowed, PcmFormat* pcm);
// What neither a player nor a recorder ("player", "recorder") takes of a PCM format that is right.
uint32_t check_samples(const char* what, const PcmFormat& f);
// sles_to_android_sampleFormat.
audio::Format sample_format(const PcmFormat& f);

}  // namespace aa::bridge::sles
