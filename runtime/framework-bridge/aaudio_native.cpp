// libaaudio.so: the functions of AAudio.h and the four of the system API, for native code. They follow
// AAudioAudio.cpp (frameworks/av/media/libaaudio, android-17.0.0_r1): what each checks itself, before the
// builder (aaudio_types.h) or the stream (aaudio_stream.h).
//
// Not done: offloaded and compressed streams, a speed that differs from the pitch, a choice of device. The error
// callback comes when the microphone goes away; the output never changes, and the routing callback and the
// presentation's end are never called.
#include <algorithm>
#include <atomic>
#include <cstdint>
#include <cstring>
#include <set>
#include <string>
#include <string_view>
#include <unordered_map>

#include "framework-bridge/aaudio_stream.h"
#include "framework-bridge/aaudio_types.h"
#include "framework-bridge/internal.h"

namespace aa::bridge::aaudio {

namespace {

using Builder = Parameters;

std::atomic<int32_t> mmap_policy{kPolicyUnspecified};

// --- The library ----------------------------------------------------------------------------------

const char* AA_SYSV convert_result(int32_t result) { return text_of_result(result); }
const char* AA_SYSV convert_state(int32_t state) { return text_of_state(state); }
int32_t AA_SYSV get_mmap_policy() { return mmap_policy; }
int32_t AA_SYSV set_mmap_policy(int32_t policy) {
  if (policy < kPolicyUnspecified || policy > kPolicyAlways) return kErrorIllegalArgument;
  mmap_policy = policy;
  return kOk;
}
// This device has no MMAP path.
int32_t AA_SYSV platform_mmap_policy(int32_t device, int32_t direction) {
  if (direction != kInput && direction != kOutput) return kErrorIllegalArgument;
  return known_device(device, direction) ? int32_t(kPolicyNever) : int32_t(kErrorIllegalArgument);
}
int32_t AA_SYSV flush_from_frame_support(const Builder*) { return 0; }  // no offloaded output

// --- The builder ----------------------------------------------------------------------------------

int32_t AA_SYSV create_builder(Builder** out) {
  if (!out) return kErrorNull;
  *out = new Builder();
  return kOk;
}
int32_t AA_SYSV delete_builder(Builder* b) {
  if (!b) return kErrorNull;
  delete b;
  return kOk;
}
template <int32_t Parameters::* kField>
void AA_SYSV set(Builder* b, int32_t value) {
  b->*kField = value;
}
void AA_SYSV set_channel_count(Builder* b, int32_t count) { b->set_channel_count(count); }
void AA_SYSV set_channel_mask(Builder* b, uint32_t mask) { b->set_channel_mask(mask); }
void AA_SYSV set_spatialized(Builder* b, bool spatialized) { b->spatialized = spatialized; }
void AA_SYSV set_privacy(Builder* b, bool sensitive) { b->privacy = sensitive; }
void AA_SYSV set_name(Builder*, const char*) {}  // for the attribution of a recording
void AA_SYSV set_data_callback(Builder* b, DataCallback* callback, void* context) {
  b->data_callback = callback;
  b->partial_callback = nullptr;
  b->data_context = context;
}
int32_t AA_SYSV set_partial_callback(Builder* b, DataCallback* callback, void* context) {
  b->partial_callback = callback;
  b->data_callback = nullptr;
  b->data_context = context;
  return kOk;
}
void AA_SYSV set_error_callback(Builder* b, ErrorCallback* callback, void* context) {
  b->error_callback = callback;
  b->error_context = context;
}
// The end of an offloaded stream, a change of device: neither happens here.
void AA_SYSV set_unused_callback(Builder*, void*, void*) {}
int32_t AA_SYSV add_tag(Builder* b, const char* tag) {
  if (!tag) return kErrorIllegalArgument;
  b->tags.insert(tag);
  size_t length = b->tags.size();
  for (const std::string& t : b->tags) length += t.size();
  if (length <= kMaxTagsSize) return kOk;
  b->tags.erase(tag);
  return kErrorOutOfRange;
}
void AA_SYSV clear_tags(Builder* b) { b->tags.clear(); }

int32_t AA_SYSV open_stream(Builder* b, Stream** out) {
  if (!b || !out) return kErrorNull;
  if (const Result result = b->validate(); result != kOk) return result;
  if (mmap_policy == kPolicyAlways) return kErrorNoService;
  return Stream::open(*b, out);
}

// --- The stream -----------------------------------------------------------------------------------

int32_t AA_SYSV release(Stream* s) { return s ? s->release() : kErrorNull; }
int32_t AA_SYSV close(Stream* s) { return s ? s->close() : kErrorNull; }
int32_t AA_SYSV request_start(Stream* s) { return s->start(); }
int32_t AA_SYSV request_pause(Stream* s) { return s->pause(); }
int32_t AA_SYSV request_flush(Stream* s) { return s->flush(); }
int32_t AA_SYSV request_stop(Stream* s) { return s->stop(); }
int32_t AA_SYSV get_state(Stream* s) { return s->shown_state(); }
int32_t AA_SYSV wait_for_change(Stream* s, int32_t from, int32_t* next, int64_t timeout_ns) {
  return s->wait_for_change(from, next, timeout_ns);
}
int32_t AA_SYSV read(Stream* s, void* buffer, int32_t frames, int64_t timeout_ns) {
  if (!buffer) return kErrorNull;
  if (frames < 0) return kErrorIllegalArgument;
  return frames == 0 ? 0 : s->read(buffer, frames, timeout_ns);
}
int32_t AA_SYSV write(Stream* s, const void* buffer, int32_t frames, int64_t timeout_ns) {
  if (!buffer) return kErrorNull;
  if (s->callback_active()) {
    log_error("write() - Cannot write to a callback stream when running.");
    return kErrorInvalidState;
  }
  if (frames < 0) return kErrorIllegalArgument;
  return frames == 0 ? 0 : s->write(buffer, frames, timeout_ns);
}
int32_t AA_SYSV set_buffer_size(Stream* s, int32_t frames) { return s->set_buffer_size(frames); }
int32_t AA_SYSV get_buffer_size(Stream* s) { return s->buffer_size(); }
int32_t AA_SYSV get_burst(Stream* s) { return s->burst; }
int32_t AA_SYSV get_xruns(Stream* s) { return s->xruns(); }
template <int32_t Parameters::* kField>
int32_t AA_SYSV get(Stream* s) {
  return s->p.*kField;
}
int32_t AA_SYSV get_hardware_rate(Stream* s) { return s->hardware().sample_rate; }
int32_t AA_SYSV get_hardware_channels(Stream* s) { return s->hardware().channels; }
int32_t AA_SYSV get_hardware_format(Stream* s) { return s->hardware().format; }
int32_t AA_SYSV get_device_ids(Stream* s, int32_t* ids, int32_t* count) {
  if (!count) return kErrorIllegalArgument;
  const int32_t there = int32_t(s->devices.size());
  const bool room = *count >= there;
  if (room && !ids) return kErrorIllegalArgument;
  *count = there;
  if (!room) return kErrorOutOfRange;
  std::copy(s->devices.begin(), s->devices.end(), ids);
  return kOk;
}
bool AA_SYSV is_spatialized(Stream* s) { return s->p.spatialized; }
bool AA_SYSV is_privacy_sensitive(Stream* s) { return s->privacy_sensitive; }
bool AA_SYSV is_mmap_used(Stream*) { return false; }
uint32_t AA_SYSV get_channel_mask(Stream* s) { return s->p.channel_mask & kChannelIndexBit ? uint32_t(kUnspecified) : s->p.channel_mask; }
int64_t AA_SYSV get_frames_written(Stream* s) { return s->frames_written(); }
int64_t AA_SYSV get_frames_read(Stream* s) { return s->frames_read(); }
int32_t AA_SYSV get_timestamp(Stream* s, int32_t clock, int64_t* position, int64_t* time_ns) {
  if (!position || !time_ns) return kErrorNull;
  if (clock != 1 && clock != 7) return kErrorIllegalArgument;  // CLOCK_MONOTONIC, CLOCK_BOOTTIME
  return s->timestamp(position, time_ns);
}
int32_t AA_SYSV set_offload_padding(Stream*, int32_t delay, int32_t padding) {
  return delay < 0 || padding < 0 ? kErrorIllegalArgument : kErrorUnimplemented;
}
int32_t AA_SYSV not_offloaded(Stream*) { return kErrorUnimplemented; }
int32_t AA_SYSV flush_from_frame(Stream*, int32_t, int64_t*) { return kErrorIllegalArgument; }
int32_t AA_SYSV set_playback(Stream* s, const PlaybackParameters* parameters) {
  return parameters ? s->set_playback(*parameters) : kErrorNull;
}
int32_t AA_SYSV get_playback(Stream* s, PlaybackParameters* out) {
  return out ? s->playback_parameters(*out) : kErrorNull;
}
int32_t AA_SYSV obtain_tags(Stream* s, char*** out) {
  const std::set<std::string>& tags = s->p.tags;
  *out = nullptr;
  if (tags.empty()) return 0;
  char** list = *out = new char*[tags.size()];
  for (const std::string& tag : tags) {
    *list = new char[kMaxTagsSize];
    std::memcpy(*list++, tag.c_str(), tag.size() + 1);  // add_tag bounds it
  }
  return int32_t(tags.size());
}
void AA_SYSV destroy_tags(Stream* s, char** tags) {
  if (!tags) return;
  for (size_t i = 0; i < s->p.tags.size(); ++i) delete[] tags[i];
  delete[] tags;
}

// Not of AAudio: clang gives it to every library built with -fsanitize=cfi, as this one is on the device, and
// calls through it are checked by it. The host's code has no such table: everything passes.
void AA_SYSV cfi_check(uint64_t, void*, void*) {}

template <typename Fn>
void* addr(Fn* fn) {
  return reinterpret_cast<void*>(fn);
}

}  // namespace
}  // namespace aa::bridge::aaudio

namespace aa::bridge {

void* aaudio_symbol(std::string_view name) {
  using namespace aaudio;
  using P = Parameters;
  static const auto* symbols = new std::unordered_map<std::string_view, void*>{
      {"AAudio_convertResultToText", addr(&convert_result)},
      {"AAudio_convertStreamStateToText", addr(&convert_state)},
      {"AAudio_createStreamBuilder", addr(&create_builder)},
      {"AAudio_getMMapPolicy", addr(&get_mmap_policy)},
      {"AAudio_setMMapPolicy", addr(&set_mmap_policy)},
      {"AAudio_getPlatformMMapPolicy", addr(&platform_mmap_policy)},
      {"AAudio_getPlatformMMapExclusivePolicy", addr(&platform_mmap_policy)},
      {"AAudio_getFlushFromFrameSupport", addr(&flush_from_frame_support)},
      {"AAudioStreamBuilder_setPerformanceMode", addr(&set<&P::performance>)},
      {"AAudioStreamBuilder_setDeviceId", addr(&set<&P::device_id>)},
      {"AAudioStreamBuilder_setDataCallback", addr(&set_data_callback)},
      {"AAudioStreamBuilder_setPartialDataCallback", addr(&set_partial_callback)},
      {"AAudioStreamBuilder_setErrorCallback", addr(&set_error_callback)},
      {"AAudioStreamBuilder_setPresentationEndCallback", addr(&set_unused_callback)},
      {"AAudioStreamBuilder_setRoutingChangedCallback", addr(&set_unused_callback)},
      {"AAudioStreamBuilder_setFramesPerDataCallback", addr(&set<&P::frames_per_callback>)},
      {"AAudioStreamBuilder_setSampleRate", addr(&set<&P::sample_rate>)},
      {"AAudioStreamBuilder_setSamplesPerFrame", addr(&set_channel_count)},
      {"AAudioStreamBuilder_setChannelCount", addr(&set_channel_count)},
      {"AAudioStreamBuilder_setChannelMask", addr(&set_channel_mask)},
      {"AAudioStreamBuilder_setFormat", addr(&set<&P::format>)},
      {"AAudioStreamBuilder_setSharingMode", addr(&set<&P::sharing>)},
      {"AAudioStreamBuilder_setDirection", addr(&set<&P::direction>)},
      {"AAudioStreamBuilder_setBufferCapacityInFrames", addr(&set<&P::capacity>)},
      {"AAudioStreamBuilder_setUsage", addr(&set<&P::usage>)},
      {"AAudioStreamBuilder_setContentType", addr(&set<&P::content>)},
      {"AAudioStreamBuilder_setInputPreset", addr(&set<&P::preset>)},
      {"AAudioStreamBuilder_setAllowedCapturePolicy", addr(&set<&P::capture>)},
      {"AAudioStreamBuilder_setSessionId", addr(&set<&P::session>)},
      {"AAudioStreamBuilder_setPrivacySensitive", addr(&set_privacy)},
      {"AAudioStreamBuilder_setPackageName", addr(&set_name)},
      {"AAudioStreamBuilder_setAttributionTag", addr(&set_name)},
      {"AAudioStreamBuilder_setSpatializationBehavior", addr(&set<&P::spatialization>)},
      {"AAudioStreamBuilder_setIsContentSpatialized", addr(&set_spatialized)},
      {"AAudioStreamBuilder_addTag", addr(&add_tag)},
      {"AAudioStreamBuilder_clearTags", addr(&clear_tags)},
      {"AAudioStreamBuilder_openStream", addr(&open_stream)},
      {"AAudioStreamBuilder_delete", addr(&delete_builder)},
      {"AAudioStream_release", addr(&release)},
      {"AAudioStream_close", addr(&close)},
      {"AAudioStream_requestStart", addr(&request_start)},
      {"AAudioStream_requestPause", addr(&request_pause)},
      {"AAudioStream_requestFlush", addr(&request_flush)},
      {"AAudioStream_requestStop", addr(&request_stop)},
      {"AAudioStream_getState", addr(&get_state)},
      {"AAudioStream_waitForStateChange", addr(&wait_for_change)},
      {"AAudioStream_read", addr(&read)},
      {"AAudioStream_write", addr(&write)},
      {"AAudioStream_setBufferSizeInFrames", addr(&set_buffer_size)},
      {"AAudioStream_getBufferSizeInFrames", addr(&get_buffer_size)},
      {"AAudioStream_getFramesPerDataCallback", addr(&get<&P::frames_per_callback>)},
      {"AAudioStream_getFramesPerBurst", addr(&get_burst)},
      {"AAudioStream_getBufferCapacityInFrames", addr(&get<&P::capacity>)},
      {"AAudioStream_getXRunCount", addr(&get_xruns)},
      {"AAudioStream_getSampleRate", addr(&get<&P::sample_rate>)},
      {"AAudioStream_getHardwareSampleRate", addr(&get_hardware_rate)},
      {"AAudioStream_getSamplesPerFrame", addr(&get<&P::channels>)},
      {"AAudioStream_getChannelCount", addr(&get<&P::channels>)},
      {"AAudioStream_getHardwareChannelCount", addr(&get_hardware_channels)},
      {"AAudioStream_getChannelMask", addr(&get_channel_mask)},
      {"AAudioStream_getFormat", addr(&get<&P::format>)},
      {"AAudioStream_getHardwareFormat", addr(&get_hardware_format)},
      {"AAudioStream_getPerformanceMode", addr(&get<&P::performance>)},
      {"AAudioStream_getDeviceId", addr(&get<&P::device_id>)},
      {"AAudioStream_getDeviceIds", addr(&get_device_ids)},
      {"AAudioStream_getSharingMode", addr(&get<&P::sharing>)},
      {"AAudioStream_getDirection", addr(&get<&P::direction>)},
      {"AAudioStream_getUsage", addr(&get<&P::usage>)},
      {"AAudioStream_getContentType", addr(&get<&P::content>)},
      {"AAudioStream_getInputPreset", addr(&get<&P::preset>)},
      {"AAudioStream_getAllowedCapturePolicy", addr(&get<&P::capture>)},
      {"AAudioStream_getSpatializationBehavior", addr(&get<&P::spatialization>)},
      {"AAudioStream_isContentSpatialized", addr(&is_spatialized)},
      {"AAudioStream_isPrivacySensitive", addr(&is_privacy_sensitive)},
      {"AAudioStream_isMMapUsed", addr(&is_mmap_used)},
      {"AAudioStream_getFramesWritten", addr(&get_frames_written)},
      {"AAudioStream_getFramesRead", addr(&get_frames_read)},
      {"AAudioStream_getSessionId", addr(&get<&P::session>)},
      {"AAudioStream_getTimestamp", addr(&get_timestamp)},
      {"AAudioStream_setOffloadDelayPadding", addr(&set_offload_padding)},
      {"AAudioStream_getOffloadDelay", addr(&not_offloaded)},
      {"AAudioStream_getOffloadPadding", addr(&not_offloaded)},
      {"AAudioStream_setOffloadEndOfStream", addr(&not_offloaded)},
      {"AAudioStream_flushFromFrame", addr(&flush_from_frame)},
      {"AAudioStream_setPlaybackParameters", addr(&set_playback)},
      {"AAudioStream_getPlaybackParameters", addr(&get_playback)},
      {"AAudioStream_obtainTags", addr(&obtain_tags)},
      {"AAudioStream_destroyTags", addr(&destroy_tags)},
      {"__cfi_check", addr(&cfi_check)},
  };
  const auto it = symbols->find(name);
  return it == symbols->end() ? nullptr : it->second;
}

}  // namespace aa::bridge
