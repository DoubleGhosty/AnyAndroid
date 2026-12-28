// android.media.ToneGenerator natives (android_media_ToneGenerator.cpp of android-17.0.0_r1) over tone_generator.h.
//
// The stream type changes nothing: this device has one output, and no volume per stream yet.
//
// Handle table: 0x114F (one entry per generator, in ToneGenerator.mNativeContext).
#include <cmath>
#include <cstdint>
#include <memory>
#include <string>
#include <utility>

#include "framework-bridge/handles.h"
#include "framework-bridge/internal.h"
#include "framework-bridge/media_bridge.h"
#include "framework-bridge/tone_generator.h"

namespace aa::bridge {

namespace {

using rt::Handle;
using rt::NativeArgs;
using rt::Runtime;

HandleTable<audio::ToneGenerator>& generators() {
  static auto* t = new HandleTable<audio::ToneGenerator>(0x114F);  // never destroyed
  return *t;
}

// mNativeContext, put to `next` when there is one.
int64_t context(Runtime& rt, Handle thiz, const int64_t* next = nullptr) {
  rt::Object& o = rt.nonnull(thiz, "ToneGenerator");
  rt::Field* f = find_field(o.klass, "mNativeContext", "J");
  if (!f || f->is_static()) rt.throw_new("Ljava/lang/NoSuchFieldError;", "mNativeContext");
  const int64_t old = int64_t(uint64_t(o.fields.at(f->slot)) | (uint64_t(o.fields.at(f->slot + 1)) << 32));
  if (next) {
    o.fields.at(f->slot) = uint32_t(uint64_t(*next));
    o.fields.at(f->slot + 1) = uint32_t(uint64_t(*next) >> 32);
  }
  return old;
}

std::shared_ptr<audio::ToneGenerator> generator_of(Runtime& rt, Handle thiz) {
  auto g = generators().get(context(rt, thiz));
  if (!g) rt.throw_new("Ljava/lang/RuntimeException;", "Method called after release()");
  return g;
}

void replace(Runtime& rt, Handle thiz, int64_t next) {
  const int64_t old = context(rt, thiz, &next);
  if (old == 0) return;
  auto g = generators().get(old);
  generators().remove(old);
  if (g) rt.run_blocking([&] { g->close(); });
}

// AudioSystem::linearToLog: half a decibel a step below 100.
float linear_to_log(int32_t volume) {
  constexpr float kConvert = -0.5f * 2.302585093f / 20.0f;
  return volume ? std::exp(float(100 - volume) * kConvert) : 0;
}

}  // namespace

void register_framework_tone_generator(rt::NativeRegistry& r) {
  const char* me = "Landroid/media/ToneGenerator;";
  r.bind(me, "native_setup", "(IILjava/lang/String;)V", [](Runtime& rt, NativeArgs& a) -> uint64_t {
    const std::string country = system_property("gsm.operator.iso-country").value_or("");
    auto g = audio::ToneGenerator::create(linear_to_log(a.i32(2)),
                                          country.empty() ? system_property("gsm.sim.operator.iso-country").value_or("") : country);
    if (!g) rt.throw_new("Ljava/lang/RuntimeException;", "Init failed");
    replace(rt, a.h(0), generators().add(std::move(g)));
    return 0;
  }, rt::ApiStatus::kPartial, "le type de flux ne change ni la sortie ni le volume");
  r.bind(me, "startTone", "(II)Z", [](Runtime& rt, NativeArgs& a) -> uint64_t {
    auto g = generator_of(rt, a.h(0));
    const int32_t tone = a.i32(1), duration = a.i32(2);
    bool started = false;
    rt.run_blocking([&] { started = g->start(tone, duration); });
    return rt::ret_bool(started);
  });
  r.bind(me, "stopTone", "()V", [](Runtime& rt, NativeArgs& a) -> uint64_t {
    auto g = generator_of(rt, a.h(0));
    rt.run_blocking([&] { g->stop(); });
    return 0;
  });
  r.bind(me, "getAudioSessionId", "()I", [](Runtime& rt, NativeArgs& a) -> uint64_t {
    return rt::ret_int(generator_of(rt, a.h(0))->session());
  });
  for (const char* name : {"release", "native_finalize"}) {
    r.bind(me, name, "()V", [](Runtime& rt, NativeArgs& a) -> uint64_t {
      replace(rt, a.h(0), 0);
      return 0;
    });
  }
}

}  // namespace aa::bridge
