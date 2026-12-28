// android.media.AudioRecord natives (android_media_AudioRecord.cpp of android-17.0.0_r1) on a device
// without a microphone, as AudioManager.getDevices tells it: nothing of the host is ever recorded.
//
// The smallest buffer is the one an audio HAL answers for a supported format, whatever is plugged in.
// native_setup fails as AudioRecord::set does when no input takes the attributes: the object stays
// STATE_UNINITIALIZED, and the others answer as they do without their native recorder.
#include <cstdint>
#include <string>

#include "framework-bridge/internal.h"

namespace aa::bridge {

namespace {

using rt::NativeArgs;
using rt::Runtime;

constexpr int32_t kJavaInvalidOperation = -3;  // AUDIO_JAVA_INVALID_OPERATION
constexpr int32_t kNativeInitFailed = -20;     // AUDIORECORD_ERROR_SETUP_NATIVEINITFAILED

// The bytes of a sample of AudioFormat.ENCODING_*, 0 when the inputs do not take it.
int32_t sample_bytes(int32_t encoding) {
  switch (encoding) {
    case 2: return 2;   // ENCODING_PCM_16BIT
    case 3: return 1;   // ENCODING_PCM_8BIT
    case 4: return 4;   // ENCODING_PCM_FLOAT
    case 21: return 3;  // ENCODING_PCM_24BIT_PACKED
    case 22: return 4;  // ENCODING_PCM_32BIT
    default: return 0;
  }
}

// AudioRecord::getMinFrameCount over the get_input_buffer_size of the usual HALs: 20 ms, rounded up
// to 32 bytes, twice (one half is written while the other is read).
int32_t min_buffer_size(int32_t rate, int32_t channels, int32_t encoding) {
  const int32_t frame = channels > 0 && channels <= 8 ? channels * sample_bytes(encoding) : 0;
  if (frame == 0 || rate < 4000 || rate > 192000) return 0;
  const int32_t size = (rate * 20 / 1000 * frame + 31) / 32 * 32;
  return size * 2 / frame * frame;
}

}  // namespace

void register_framework_audio_record(rt::NativeRegistry& r) {
  const char* c = "Landroid/media/AudioRecord;";
  const char* none = "pas de microphone";
  auto quiet = [](Runtime&, NativeArgs&) -> uint64_t { return 0; };
  r.bind(c, "native_get_min_buff_size", "(III)I", [](Runtime&, NativeArgs& a) -> uint64_t {
    return rt::ret_int(min_buffer_size(a.i32(0), a.i32(1), a.i32(2)));
  });
  r.bind(c, "native_setup",
         "(Ljava/lang/Object;Ljava/lang/Object;[ILjava/lang/Object;II[ILandroid/os/Parcel;JII)I",
         [](Runtime&, NativeArgs&) -> uint64_t { return rt::ret_int(kNativeInitFailed); }, rt::ApiStatus::kPartial, none);
  r.bind(c, "native_release", "()V", quiet);
  r.bind(c, "native_finalize", "()V", quiet);
  r.bind(c, "native_enableDeviceCallback", "()V", quiet);
  r.bind(c, "native_disableDeviceCallback", "()V", quiet);
  r.bind(c, "native_setInputDevice", "(I)Z", quiet);
  r.bind(c, "native_getRoutedDeviceIds", "()[I", quiet);
  // AudioRecord reads the sources MediaRecorder knows, whose class initializer looks up its fields; the
  // rest of MediaRecorder is not done.
  r.bind("Landroid/media/MediaRecorder;", "native_init", "()V", quiet);
  // Without a recorder (getAudioRecord() null).
  for (const char* signature : {"([BIIZ)I", "([SIIZ)I", "([FIIZ)I"}) {
    const char* name = signature[2] == 'B'   ? "native_read_in_byte_array"
                       : signature[2] == 'S' ? "native_read_in_short_array"
                                             : "native_read_in_float_array";
    r.bind(c, name, signature, [](Runtime&, NativeArgs&) -> uint64_t { return rt::ret_int(kJavaInvalidOperation); });
  }
  r.bind(c, "native_read_in_direct_buffer", "(Ljava/lang/Object;IZ)I",
         [](Runtime&, NativeArgs&) -> uint64_t { return rt::ret_int(kJavaInvalidOperation); });
  struct Refused {
    const char* name;
    const char* signature;
    const char* what;  // the function of the message, empty: no message
  };
  static constexpr Refused kRefused[] = {
      {"native_start", "(II)I", ""},
      {"native_stop", "()V", ""},
      {"native_getMetrics", "()Landroid/os/PersistableBundle;", ""},
      {"native_get_buffer_size_in_frames", "()I", "frameCount()"},
      {"native_set_marker_pos", "(I)I", "setMarkerPosition()"},
      {"native_get_marker_pos", "()I", "getMarkerPosition()"},
      {"native_set_pos_update_period", "(I)I", "setPositionUpdatePeriod()"},
      {"native_get_pos_update_period", "()I", "getPositionUpdatePeriod()"},
      {"native_get_timestamp", "(Landroid/media/AudioTimestamp;I)I", "getTimestamp()"},
      {"native_get_active_microphones", "(Ljava/util/ArrayList;)I", "getActiveMicrophones()"},
      {"native_set_preferred_microphone_direction", "(I)I", "setPreferredMicrophoneDirection()"},
      {"native_set_preferred_microphone_field_dimension", "(F)I", "setPreferredMicrophoneFieldDimension()"},
      {"native_setLogSessionId", "(Ljava/lang/String;)V", "setLogSessionId()"},
      {"native_shareAudioHistory", "(Ljava/lang/String;J)I", "setLogSessionId()"},
      {"native_getPortId", "()I", "getId()"},
  };
  for (const Refused& refused : kRefused) {
    const char* what = refused.what;
    r.bind(c, refused.name, refused.signature, [what](Runtime& rt, NativeArgs&) -> uint64_t {
      const std::string message = std::string("Unable to retrieve AudioRecord pointer for ") + what;
      rt.throw_new("Ljava/lang/IllegalStateException;", *what ? message.c_str() : "");
      return 0;
    });
  }
}

}  // namespace aa::bridge
