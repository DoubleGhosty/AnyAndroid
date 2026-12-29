#include "framework-bridge/audio_input.h"

#include <algorithm>
#include <cstddef>
#include <cstring>
#include <string>

#include "framework-bridge/audio_capture.h"
#include "framework-bridge/internal.h"
#include "framework-bridge/media_bridge.h"

namespace aa::bridge {

namespace {

constexpr const char* kInput = "Laa/host/AudioInput;";

// AudioFormat.ENCODING_*.
int32_t encoding_of(audio::Format format) {
  switch (format) {
    case audio::Format::kPcm8: return 3;
    case audio::Format::kFloat: return 4;
    case audio::Format::kPcm24: return 21;
    case audio::Format::kPcm32: return 22;
    default: return 2;
  }
}

void tell(rt::Runtime& rt, const char* method, const InputClient& client) {
  try {
    rt.call_static(kInput, method, "(II)V", {uint32_t(client.port), uint32_t(client.recorder)});
  } catch (const rt::JavaThrow&) {
    // The system's process is going away.
  }
}

// The memory of the silenced recordings: one for all the processes of the device, as that of the volumes.
std::string capture_domain() { return "Local\\anyandroid-capture-" + std::to_string(device_process_id()); }

}  // namespace

int32_t input_open(rt::Runtime& rt, const InputRequest& request, InputClient& client) {
  client.session = request.session > 0 ? request.session : audio::new_unique_id(audio::kUseSession);
  rt::Handle answer = rt::kNull;
  try {
    answer = rt::Handle(rt.call_static(
        kInput, "open", "(Landroid/os/Parcel;IIIIIZI)[I",
        {request.attribution, uint32_t(request.source), uint32_t(request.flags), uint32_t(client.session), request.sample_rate,
         request.channel_mask, uint32_t(request.index_mask), uint32_t(encoding_of(request.format))}));
  } catch (const rt::JavaThrow&) {
    return kInputError;  // no services: nothing gives the microphone
  }
  const auto& given = rt.array(answer, "int[]");
  int32_t values[3] = {};
  std::memcpy(values, given.data.data(), std::min(sizeof values, size_t(given.length) * sizeof(int32_t)));
  if (given.length < 3) return values[0];
  client.port = values[0];
  client.recorder = values[1];
  client.device = values[2];
  return kInputOk;
}

bool input_allowed(rt::Runtime& rt, rt::Handle attribution, const char* permission) {
  try {
    rt::GlobalRef name(rt, rt.new_string_utf8(permission));
    return rt.call_static(kInput, "allowed", "(Landroid/os/Parcel;Ljava/lang/String;)Z", {attribution, name.get()}) != 0;
  } catch (const rt::JavaThrow&) {
    return false;
  }
}

int32_t input_start(rt::Runtime& rt, const InputClient& client) {
  try {
    return int32_t(rt.call_static(kInput, "start", "(I)I", {uint32_t(client.port)}));
  } catch (const rt::JavaThrow&) {
    return kInputInvalidOperation;
  }
}

void input_started(rt::Runtime& rt, const InputClient& client) { tell(rt, "started", client); }
void input_stop(rt::Runtime& rt, const InputClient& client) { tell(rt, "stop", client); }
void input_release(rt::Runtime& rt, const InputClient& client) { tell(rt, "release", client); }

void register_framework_audio_input(rt::NativeRegistry& r) {
  audio::set_capture_domain(capture_domain);
  // The system's side: AudioFlinger::setRecordSilenced, and the microphone of the device.
  const char* policy = "Laa/host/services/AudioPolicyService;";
  r.bind(policy, "nativeSetRecordSilenced", "(IZ)Z", [](rt::Runtime&, rt::NativeArgs& a) -> uint64_t {
    return rt::ret_bool(audio::set_record_silenced(a.i32(0), a.z(1)));
  });
  r.bind(policy, "nativeForgetRecord", "(I)V", [](rt::Runtime&, rt::NativeArgs& a) -> uint64_t {
    audio::forget_record(a.i32(0));
    return 0;
  });
  r.bind(policy, "nativeMicrophonePresent", "()Z",
         [](rt::Runtime&, rt::NativeArgs&) -> uint64_t { return rt::ret_bool(audio::microphone_present()); });

  const char* as = "Landroid/media/AudioSystem;";
  r.bind(as, "muteMicrophone", "(Z)I", [](rt::Runtime&, rt::NativeArgs& a) -> uint64_t {
    audio::set_microphone_mute(a.z(0));
    return rt::ret_int(0);
  });
  r.bind(as, "isMicrophoneMuted", "()Z",
         [](rt::Runtime&, rt::NativeArgs&) -> uint64_t { return rt::ret_bool(audio::microphone_muted()); });
  r.bind(as, "isSourceActive", "(I)Z", [](rt::Runtime& rt, rt::NativeArgs& a) -> uint64_t {
    if (!audio::microphone_present()) return rt::ret_bool(false);
    return rt.call_static(kInput, "isSourceActive", "(I)Z", {uint32_t(a.i32(0))});
  });
}

}  // namespace aa::bridge
