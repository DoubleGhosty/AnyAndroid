// The checks of opensles_data.h.
#include "framework-bridge/opensles_data.h"

#include <cstddef>
#include <cstring>
#include <mutex>

namespace aa::bridge::sles {

uint32_t type_of(const void* data) {
  uint32_t type = 0;
  if (data) std::memcpy(&type, data, sizeof type);
  return type;
}

uint32_t check_locator(const char* name, const void* locator, uint32_t allowed, std::shared_ptr<Object>* mix) {
  const uint32_t type = type_of(locator);
  uint32_t result = kSuccess;
  uint32_t is = 0;
  if (locator) {
    switch (type) {
      case kAddress: {
        const auto* a = static_cast<const AddressLocator*>(locator);
        if (a->length > 0 && !a->address) result = kParameterInvalid;
        is = kMayBeAddress;
        break;
      }
      case kBufferQueue:
      case kAndroidSimpleBufferQueue:
      case kAndroidBufferQueue: {
        const uint32_t buffers = static_cast<const QueueLocator*>(locator)->buffers;
        if (buffers < 1 || buffers > 255) {
          log_error("%s: numBuffers=%u", name, buffers);
          result = kParameterInvalid;
        }
        is = type == kBufferQueue ? kMayBeBufferQueue : type == kAndroidBufferQueue ? kMayBeAndroidBufferQueue : kMayBeAndroidSimpleBufferQueue;
        break;
      }
      case kUri:
        if (!static_cast<const PointerLocator*>(locator)->pointer) {
          log_error("%s: invalid URI=NULL", name);
          result = kParameterInvalid;
        }
        is = kMayBeUri;
        break;
      case kAndroidFd: {
        int32_t fd;
        std::memcpy(&fd, static_cast<const uint8_t*>(locator) + 4, sizeof fd);
        if (fd < 0) result = kParameterInvalid;
        is = kMayBeAndroidFd;
        break;
      }
      case kOutputMix: {
        // AcquireStrongRef.
        const auto* self = static_cast<const Itf*>(static_cast<const PointerLocator*>(locator)->pointer);
        if (!self || self->object->cls.object_id != kOutputMixId) {
          result = kParameterInvalid;
        } else {
          Object& o = *self->object;
          std::lock_guard<std::mutex> guard(o.lock);
          if (o.state != ObjectState::kRealized) {
            result = kPreconditionsViolated;
          } else if (allowed & kMayBeOutputMix) {
            o.references++;
            *mix = o.shared_from_this();
          }
        }
        if (result != kSuccess) {
          log_error("%s: locatorType=SL_DATALOCATOR_OUTPUTMIX, but outputMix field %p does not refer to an "
                    "SL_OBJECTID_OUTPUTMIX or the output mix is not realized", name, static_cast<const void*>(self));
        }
        is = kMayBeOutputMix;
        break;
      }
      case kIoDevice: {
        // The default ones, by their identifiers: no device is an object here.
        const auto* d = static_cast<const DeviceLocator*>(locator);
        const uint32_t usual = d->device_type == kAudioInput ? 0xFFFFFFFFu : d->device_type == kLedArray ? 0xFFFFFFFDu : 0xFFFFFFFEu;
        if (d->device_type < kAudioInput || d->device_type > kVibra || d->device || d->device_id != usual) {
          log_error("%s: invalid device: deviceType=%u, deviceID=%u, device %p", name, d->device_type, d->device_id, d->device);
          result = kParameterInvalid;
        }
        is = kMayBeIoDevice;
        break;
      }
      case kMidiBufferQueue:
        break;
      default:
        log_error("%s: locatorType=%u", name, type);
        result = kParameterInvalid;
        break;
    }
  }
  if (result == kSuccess && !(allowed & is)) {
    log_error("%s: data locator type 0x%x not allowed", name, type);
    result = kContentUnsupported;
  }
  return result;
}

namespace {

uint32_t channels_in(uint32_t mask) {
  return uint32_t(__builtin_popcount(mask & (mask & audio::kIndexMask ? 0x7FFFFFFFu : 0x3FFFFu)));
}

// checkDataFormat for PCM; the mask is completed.
uint32_t check_pcm(const char* name, const void* data, bool output, PcmFormat* out) {
  PcmFormat& f = *out;
  f = {};
  std::memcpy(&f, data, offsetof(PcmFormat, representation));
  const bool ex = f.type == kPcmEx;
  uint32_t result = kSuccess;
  if (ex) {
    f.representation = static_cast<const PcmFormat*>(data)->representation;
    if (f.representation < kSigned || f.representation > kFloat) {
      log_error("%s: unsupported representation: %u", name, f.representation);
      result = kParameterInvalid;
    }
  }
  if (f.channels == 0) result = kParameterInvalid;
  if (f.channels > 8) result = kContentUnsupported;
  if (result != kSuccess) {
    log_error("%s: numChannels=%u", name, f.channels);
    return result;
  }
  if (f.rate_mhz == 0 || f.rate_mhz < 8000000 || f.rate_mhz > 192000000) {
    log_error("%s: samplesPerSec=%u", name, f.rate_mhz);
    return f.rate_mhz == 0 ? kParameterInvalid : kContentUnsupported;
  }
  bool container = false;
  switch (f.container) {
    case 8:
      container = !ex || f.representation == kUnsigned;
      break;
    case 16:
    case 24:
      container = !ex || f.representation == kSigned;
      break;
    case 32:
      container = !ex || f.representation == kSigned || f.representation == kFloat;
      break;
    default:
      break;
  }
  if (!container || f.bits == 0 || f.bits > f.container) {
    log_error("%s: containerSize=%u, bitsPerSample=%u", name, f.container, f.bits);
    return kParameterInvalid;
  }
  if (f.mask == 0) {
    static constexpr uint32_t kOut[] = {0, 0x1, 0x3, 0x7, 0x33, 0x37, 0x3F, 0x13F, 0x63F};  // sles_channel_out_mask_from_count
    f.mask = !output && f.channels > 2 ? audio::kIndexMask | ((1u << f.channels) - 1) : kOut[f.channels];
  }
  if (channels_in(f.mask) != f.channels) {
    log_error("%s: requested %u channels but mask (0x%x) has %u channel bits set", name, f.channels, f.mask, channels_in(f.mask));
    return kParameterInvalid;
  }
  if (f.endianness != kBigEndian && f.endianness != kLittleEndian) {
    log_error("%s: endianness=%u", name, f.endianness);
    return kParameterInvalid;
  }
  return kSuccess;
}

}  // namespace

uint32_t check_format(const char* name, const void* format, bool output, bool pcm_allowed, PcmFormat* pcm) {
  const uint32_t type = type_of(format);
  bool allowed = false;
  switch (type) {
    case kPcm:
    case kPcmEx:
      if (const uint32_t result = check_pcm(name, format, output, pcm); result != kSuccess) return result;
      allowed = pcm_allowed;
      break;
    case kMime:
      allowed = !pcm_allowed;
      break;
    default:
      if (format) {
        log_error("%s: formatType=%u", name, type);
        return kParameterInvalid;
      }
      break;
  }
  if (allowed) return kSuccess;
  log_error("%s: data format %u not allowed", name, type);
  return kContentUnsupported;
}

uint32_t check_samples(const char* what, const PcmFormat& f) {
  if (f.endianness != kLittleEndian) {
    log_error("Cannot create audio %s: unsupported byte order %u", what, f.endianness);
    return kContentUnsupported;
  }
  if (f.container != f.bits) {
    log_error("Cannot create audio %s: unsupported container size %u bits for sample depth %u bits", what, f.container, f.bits);
    return kContentUnsupported;
  }
  return kSuccess;
}

audio::Format sample_format(const PcmFormat& f) {
  switch (f.container) {
    case 8: return audio::Format::kPcm8;
    case 16: return audio::Format::kPcm16;
    case 24: return audio::Format::kPcm24;
    default: return f.type == kPcmEx && f.representation == kFloat ? audio::Format::kFloat : audio::Format::kPcm32;
  }
}

}  // namespace aa::bridge::sles
