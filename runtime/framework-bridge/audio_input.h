#pragma once
// What a recorder of the application (AudioRecord, AAudio, OpenSL ES) says to the services of the system and hears
// from them: AudioRecord.cpp's side of the audio policy and of the recording monitor, through aa.host.AudioInput.
// Called with the runtime's lock.
#include <cstdint>

#include "dex-engine/runtime.h"
#include "framework-bridge/audio_flinger.h"

namespace aa::bridge {

// The port of the microphone among the audio devices (AudioDeviceInfo.getId); 1 is the speaker's.
constexpr int32_t kMicrophonePort = 2;
// What links it to the recordings (AudioPatch): AUDIO_UNIQUE_ID_USE_PATCH is 4.
constexpr int32_t kMicrophonePatch = 12;

struct InputRequest {
  rt::Handle attribution = rt::kNull;  // a Parcel of an AttributionSourceState; none: this process
  int32_t source = 0;                  // MediaRecorder.AudioSource
  int32_t flags = 0;                   // of the AudioAttributes
  int32_t session = 0;                 // 0: a new one
  uint32_t sample_rate = 0;
  uint32_t channel_mask = 0;  // AudioFormat.CHANNEL_IN_*, or bits when index_mask
  bool index_mask = false;
  audio::Format format = audio::Format::kPcm16;
};

struct InputClient {
  int32_t port = 0;      // its port in the policy, the one audio_capture.h silences
  int32_t recorder = 0;  // its id in the recording monitor (RIID)
  int32_t session = 0;
  int32_t device = 0;
};

// What these give: AUDIO_JAVA_SUCCESS and its errors, which android::status_t also has under other values.
constexpr int32_t kInputOk = 0, kInputError = -1, kInputBadValue = -2, kInputInvalidOperation = -3, kInputPermissionDenied = -4,
                  kInputDeadObject = -6;

// Whether the application the attribution names (a Parcel, as above) holds the permission: what MediaRecorderClient asks
// before a source. False without services.
bool input_allowed(rt::Runtime& rt, rt::Handle attribution, const char* permission);
// AudioPolicyManager::getInputForAttr: an error when nothing takes the request or the permission is missing.
int32_t input_open(rt::Runtime& rt, const InputRequest& request, InputClient& client);
// AudioSystem::startInput.
int32_t input_start(rt::Runtime& rt, const InputClient& client);
// The recorder has started (RecordingActivityTracker::recordingStarted).
void input_started(rt::Runtime& rt, const InputClient& client);
void input_stop(rt::Runtime& rt, const InputClient& client);
void input_release(rt::Runtime& rt, const InputClient& client);

}  // namespace aa::bridge
