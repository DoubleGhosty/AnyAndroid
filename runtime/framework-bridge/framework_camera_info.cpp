// What the host's camera is, for Java. aa.host.HostCamera, for the service "media.camera".
//
// android.media.CamcorderProfile and CameraProfile (android_media_MediaProfiles.cpp, MediaProfiles.cpp, android-17.0.0_r1):
// the films the camera can make, as /vendor/etc/media_profiles.xml says on a device: H.264 and AAC in an MP4, for each size
// that the camera gives (aa.host.CameraFacts). None for a device without a camera. As there, this is what the device was made
// for: a webcam that is unplugged keeps them, and none is looked for here.
#include <algorithm>
#include <array>
#include <cstdint>
#include <cstring>
#include <iterator>
#include <string>
#include <vector>

#include "framework-bridge/bridge.h"
#include "framework-bridge/camera_metadata.h"
#include "framework-bridge/host_camera.h"
#include "framework-bridge/internal.h"
#include "framework-bridge/media_recorder.h"

namespace aa::bridge {

namespace {

using rt::Handle;
using rt::kNull;
using rt::NativeArgs;
using rt::Runtime;
using media::kRecordH264;

constexpr const char* kRuntimeException = "Ljava/lang/RuntimeException;";
constexpr int32_t kLow = 0, kHigh = 1, kLast = 13, kTimeLapse = 1000, kHighSpeed = 2000, kHighSpeedLast = 2008;
constexpr int32_t kMpeg4 = 2, kAac = 3, kSeconds = 30, kSampleRate = 48000, kChannels = 2, kSoundRate = 156000;

struct Film {
  int32_t quality, width, height, bits;
};
// From the smallest to the largest; the rates are those of a phone's media_profiles.xml, at 30 pictures a second.
constexpr std::array<Film, 9> kFilms = {{{2, 176, 144, 192'000},
                                         {7, 320, 240, 512'000},
                                         {3, 352, 288, 1'200'000},
                                         {9, 640, 480, 2'000'000},
                                         {4, 720, 480, 2'500'000},
                                         {5, 1280, 720, 10'000'000},
                                         {6, 1920, 1080, 17'000'000},
                                         {11, 2560, 1440, 30'000'000},
                                         {8, 3840, 2160, 48'000'000}}};

// isCamcorderQualityKnown; the quality without its time lapse, -1 for a high speed one, which no webcam has.
int32_t quality_of(Runtime& rt, int32_t quality) {
  if (quality >= kLow && quality <= kLast) return quality;
  if (quality >= kTimeLapse && quality <= kTimeLapse + kLast) return quality - kTimeLapse;
  if (quality < kHighSpeed || quality > kHighSpeedLast) rt.throw_new(kRuntimeException, "Unknown camcorder profile quality");
  return -1;
}

const Film* film_of(Runtime& rt, int32_t camera, int32_t quality) {
  const int32_t q = quality_of(rt, quality);
  const camera::Options& o = camera::options();
  if (camera != 0 || q < 0 || o.kind == camera::Options::Kind::kNone) return nullptr;
  const Film* found = nullptr;
  for (const Film& f : kFilms) {
    if (f.width > o.width || f.height > o.height) continue;
    if (f.quality == q || q == kHigh) found = &f;
    if (q == kLow) return &f;
  }
  return found;
}

int32_t rate_of() { return std::min(30, camera::options().fps); }

uint64_t profile(Runtime& rt, NativeArgs& a) {
  const Film* f = film_of(rt, a.i32(0), a.i32(1));
  if (!f) rt.throw_new(kRuntimeException, "Error retrieving camcorder profile params");
  const int32_t values[] = {kSeconds, a.i32(1), kMpeg4, kRecordH264, f->bits, rate_of(), f->width, f->height,
                            kAac, kSoundRate, kSampleRate, kChannels};
  return rt::ret_obj(construct(rt, "Landroid/media/CamcorderProfile;", "(IIIIIIIIIIII)V",
                               std::vector<uint32_t>(std::begin(values), std::end(values))));
}

uint64_t profiles(Runtime& rt, NativeArgs& a) {
  const Film* f = film_of(rt, a.i32(0), a.i32(1));
  if (!f) return rt::ret_obj(kNull);
  const auto one = [&](const char* type, const char* signature, std::vector<int32_t> values) {
    const Handle array = rt.new_array("[" + std::string(type), 1);
    const Handle made = construct(rt, type, signature, std::vector<uint32_t>(values.begin(), values.end()));
    std::memcpy(rt.array(array, "Object[]").data.data(), &made, sizeof made);
    return array;
  };
  // Codec, size, rate, bits, profile (none said), 4:2:0, 8 bits, no HDR.
  const Handle video = one("Landroid/media/EncoderProfiles$VideoProfile;", "(IIIIIIIII)V",
                           {kRecordH264, f->width, f->height, rate_of(), f->bits, -1, 0, 8, 0});
  const char* sound = "Landroid/media/EncoderProfiles$AudioProfile;";
  const Handle audio = a.i32(1) >= kTimeLapse ? rt.new_array("[" + std::string(sound), 0)
                                              : one(sound, "(IIIII)V", {kAac, kChannels, kSampleRate, kSoundRate, -1});
  return rt::ret_obj(construct(rt, "Landroid/media/EncoderProfiles;",
                               "(II[Landroid/media/EncoderProfiles$VideoProfile;[Landroid/media/EncoderProfiles$AudioProfile;)V",
                               {uint32_t(kSeconds), uint32_t(kMpeg4), video, audio}));
}

}  // namespace

void register_framework_camera_info(rt::NativeRegistry& r) {
  const char* host = "Laa/host/HostCamera;";
  r.bind(host, "nativePresent", "()Z", [](Runtime& rt, NativeArgs&) -> uint64_t {
    bool there = false;
    rt.run_blocking([&] { there = camera::present(); });
    return there ? 1 : 0;
  });
  r.bind(host, "nativeInfo", "()[I", [](Runtime& rt, NativeArgs&) -> uint64_t {
    const camera::Options& o = camera::options();
    const int32_t info[4] = {o.front ? 1 : 0, o.width, o.height, o.fps};
    const Handle array = rt.new_array("[I", 4);
    std::memcpy(rt.array(array, "int[]").data.data(), info, sizeof info);
    return rt::ret_obj(array);
  });
  r.bind(host, "nativeGone", "()V", [](Runtime&, NativeArgs&) -> uint64_t {
    camera::gone();
    return 0;
  });

  const auto nothing = [](Runtime&, NativeArgs&) -> uint64_t { return 0; };
  const char* p = "Landroid/media/CamcorderProfile;";
  r.bind(p, "native_init", "()V", nothing);
  r.bind(p, "native_has_camcorder_profile", "(II)Z", [](Runtime& rt, NativeArgs& a) -> uint64_t {
    return rt::ret_bool(film_of(rt, a.i32(0), a.i32(1)) != nullptr);
  });
  r.bind(p, "native_get_camcorder_profile", "(II)Landroid/media/CamcorderProfile;", profile);
  r.bind(p, "native_get_camcorder_profiles", "(IIZ)Landroid/media/EncoderProfiles;", profiles);

  // The qualities of a photograph: createDefaultImageEncodingQualityLevels.
  const char* c = "Landroid/media/CameraProfile;";
  r.bind(c, "native_init", "()V", nothing);
  r.bind(c, "native_get_num_image_encoding_quality_levels", "(I)I",
         [](Runtime&, NativeArgs&) -> uint64_t { return rt::ret_int(3); });
  r.bind(c, "native_get_image_encoding_quality_level", "(II)I", [](Runtime& rt, NativeArgs& a) -> uint64_t {
    if (a.i32(1) < 0 || a.i32(1) > 2) rt.throw_new(kRuntimeException, "Unexpected Jpeg encoding quality levels");
    return rt::ret_int(70 + 10 * a.i32(1));
  });
}

}  // namespace aa::bridge
