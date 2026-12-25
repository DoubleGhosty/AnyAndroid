// libOpenSLES.so: slCreateEngine, the objects' common part, the engine and the output mix, after
// frameworks/wilhelm at android-17.0.0_r1 (entry.cpp, sles.cpp, itf/IObject.cpp, itf/IEngine.cpp,
// itf/IDynamicInterfaceManagement.cpp, itf/IOutputMix.cpp, objects/). The audio player is in
// opensles_player.cpp.
//
// The device it describes has no audio effects: an effect's interface is accepted at creation, as
// wilhelm does, and refused by GetInterface; SLAndroidEffectCapabilitiesItf counts none.
//
// Not done: audio recorders (CreateAudioRecorder answers SL_RESULT_FEATURE_UNSUPPORTED, and the engine
// says that class does not exist). LED, vibra, MIDI, listener, 3D groups and metadata extractors are
// refused by wilhelm itself.
//
// One difference: a callback may destroy its own object (SLObjectItf::Destroy then does not wait for
// it); on Android that call never returns.

#include <algorithm>
#include <cstdarg>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <memory>
#include <mutex>
#include <string_view>
#include <unordered_map>
#include <utility>

#include "bionic/bionic.h"
#include "elf/elf_loader.h"  // AA_SYSV
#include "framework-bridge/internal.h"
#include "framework-bridge/opensles_objects.h"
#include "framework-bridge/opensles_track.h"

namespace aa::bridge::sles {

const InterfaceId kInterfaceIds[kInterfaceNumbers] = {
#define X(name, low, mid, hi, seq, ...) {low, mid, hi, seq, {__VA_ARGS__}},
    AA_SLES_INTERFACES(X)
#undef X
};

int interface_number(const InterfaceId* id) {
  static_assert(sizeof(InterfaceId) == 16);
  for (int i = 0; i < kInterfaceNumbers; ++i) {
    if (std::memcmp(id, &kInterfaceIds[i], sizeof(InterfaceId)) == 0) return i;
  }
  return -1;
}

const InterfaceSlot* find_slot(const Class& cls, int number, uint32_t* index) {
  // Both queues of a player are one interface (MPH_to.c).
  if (cls.object_id == kAudioPlayerId && number == k_ANDROIDSIMPLEBUFFERQUEUE) number = k_BUFFERQUEUE;
  for (uint32_t i = 0; i < cls.interfaces.size(); ++i) {
    if (cls.interfaces[i].number != number) continue;
    if (index) *index = i;
    return &cls.interfaces[i];
  }
  return nullptr;
}

namespace {

void log_line(int priority, const char* format, va_list args) {
  char line[512];
  std::vsnprintf(line, sizeof line, format, args);
  reinterpret_cast<int(AA_SYSV*)(int, const char*, const char*)>(bionic::lookup("__android_log_write"))(priority, "libOpenSLES", line);
}

}  // namespace

void log_error(const char* format, ...) {
  va_list args;
  va_start(args, format);
  log_line(6, format, args);
  va_end(args);
}
void log_info(const char* format, ...) {
  va_list args;
  va_start(args, format);
  log_line(4, format, args);
  va_end(args);
}

Object::Object(const Class& class_of, uint32_t exposed_mask, std::shared_ptr<Engine> of_engine)
    : cls(class_of), engine(std::move(of_engine)) {
  for (uint32_t i = 0; i < cls.interfaces.size(); ++i) {
    const InterfaceSlot& slot = cls.interfaces[i];
    itfs[i] = {slot.table, this};
    if (!slot.table && slot.exposed) continue;  // kUninitialized
    itf_states[i] = (exposed_mask >> i & 1) && slot.exposed ? ItfState::kExposed : ItfState::kInitialized;
  }
}

bool Object::has(int number) const {
  uint32_t index = 0;
  return find_slot(cls, number, &index) && (itf_states[index] == ItfState::kExposed || itf_states[index] == ItfState::kAdded);
}

Itf* Object::itf(int number) {
  uint32_t index = 0;
  return find_slot(cls, number, &index) ? &itfs[index] : nullptr;
}

uint32_t check_interfaces(const Class& cls, uint32_t count, const InterfaceId* const* ids, const uint32_t* required,
                          uint32_t* exposed_mask, uint32_t* required_mask) {
  uint32_t exposed = 0, needed = 0;
  for (uint32_t i = 0; i < cls.interfaces.size(); ++i) {
    const Kind kind = cls.interfaces[i].kind;
    if (kind == Kind::kImplicit || kind == Kind::kImplicitPrerealize) exposed |= 1u << i;
  }
  if (count > 0) {
    if (!ids || !required) return kParameterInvalid;
    bool missing = false;
    for (uint32_t i = 0; i < count; ++i) {
      if (!ids[i]) return kParameterInvalid;
      const int number = interface_number(ids[i]);
      uint32_t index = 0;
      const InterfaceSlot* slot = number < 0 ? nullptr : find_slot(cls, number, &index);
      if (!slot || slot->kind == Kind::kUnavailable) {
        if (required[i]) {
          log_error("class %s interface %u required but unavailable MPH=%d", cls.name, i, number);
          missing = true;
        }
        continue;
      }
      if (required[i]) needed |= 1u << index;
      exposed |= 1u << index;
    }
    if (missing) return kFeatureUnsupported;
  }
  *exposed_mask = exposed;
  if (required_mask) *required_mask = needed;
  return kSuccess;
}

bool publish(const std::shared_ptr<Object>& object) {
  if (object->engine) {
    std::lock_guard<std::mutex> guard(object->engine->lock);
    if (object->engine->objects >= 32) {
      log_error("Too many objects");
      return false;
    }
    object->engine->objects++;
  }
  object->self = object;
  return true;
}

void unpublish(Object& object) {
  if (object.engine) {
    std::lock_guard<std::mutex> guard(object.engine->lock);
    object.engine->objects--;
  }
  object.self.reset();
}

namespace {

using audio::run_native_thread;

// The one engine of a process, and how many times it was created.
struct TheEngine {
  std::mutex lock;
  std::shared_ptr<Engine> engine;
  uint32_t references = 0;
};
TheEngine& the_engine() {
  static auto* e = new TheEngine();  // never destroyed: the application's threads may outlive main
  return *e;
}

// --- SLObjectItf ----------------------------------------------------------------------------------

constexpr uint32_t kAsyncTermination = 2;  // SL_OBJECT_EVENT_, SL_DYNAMIC_ITF_EVENT_ASYNC_TERMINATION

uint32_t shown(ObjectState state) {
  return state <= ObjectState::kSuspended ? uint32_t(state) : uint32_t(ObjectState::kUnrealized);
}

// Realizes with the lock held, which it releases, then tells the callback if the call was asynchronous.
uint32_t finish_realize(Object& o, std::unique_lock<std::mutex>& guard, bool async) {
  const uint32_t result = o.state == ObjectState::kAborted ? uint32_t(kOperationAborted) : o.realize();
  o.state = result == kSuccess ? ObjectState::kRealized : ObjectState::kUnrealized;
  const uint32_t state = uint32_t(o.state);
  ObjectCallback* callback = o.object_callback;
  const void* context = o.object_context;
  guard.unlock();
  o.changed.notify_all();
  if (async && callback) callback(&o.itfs[0], context, kAsyncTermination, result, state, nullptr);
  return result;
}

uint32_t AA_SYSV object_realize(const Itf* self, uint32_t async) {
  Object& o = of<Object>(self);
  std::unique_lock<std::mutex> guard(o.lock);
  if (o.state != ObjectState::kUnrealized) {
    if (o.cls.object_id == kEngineId && o.state == ObjectState::kRealized) {
      TheEngine& e = the_engine();
      std::lock_guard<std::mutex> engine_guard(e.lock);
      if (e.references > 1) return kSuccess;  // shared
    }
    return kPreconditionsViolated;
  }
  if (!async || o.cls.object_id == kEngineId) {
    o.state = ObjectState::kRealizing;
    return finish_realize(o, guard, async != 0);
  }
  o.state = ObjectState::kRealizingAsync;
  const bool started = run_native_thread("SLES realize", [object = o.shared_from_this()] {
    std::unique_lock<std::mutex> object_guard(object->lock);
    finish_realize(*object, object_guard, true);
  });
  if (started) return kSuccess;
  o.state = ObjectState::kUnrealized;
  return kResourceError;
}

// No object is ever suspended: there is no loss of control.
uint32_t AA_SYSV object_resume(const Itf*, uint32_t) { return kPreconditionsViolated; }

uint32_t AA_SYSV object_get_state(const Itf* self, uint32_t* state) {
  if (!state) return kParameterInvalid;
  Object& o = of<Object>(self);
  std::lock_guard<std::mutex> guard(o.lock);
  *state = shown(o.state);
  return kSuccess;
}

uint32_t find_interface(Object& o, const InterfaceId* iid, const Itf** out) {
  if (!iid) return kParameterInvalid;
  const int number = interface_number(iid);
  uint32_t index = 0;
  const InterfaceSlot* slot = number < 0 ? nullptr : find_slot(o.cls, number, &index);
  if (!slot) return kFeatureUnsupported;
  std::lock_guard<std::mutex> guard(o.lock);
  if (o.state != ObjectState::kRealized && slot->kind != Kind::kImplicitPrerealize && slot->kind != Kind::kExplicitPrerealize) {
    return kPreconditionsViolated;
  }
  if (o.refuses(number)) return kFeatureUnsupported;
  if (o.itf_states[index] != ItfState::kExposed && o.itf_states[index] != ItfState::kAdded) return kFeatureUnsupported;
  *out = &o.itfs[index];
  return kSuccess;
}

uint32_t AA_SYSV object_get_interface(const Itf* self, const InterfaceId* iid, const Itf** out) {
  if (!out) return kParameterInvalid;
  *out = nullptr;
  return find_interface(of<Object>(self), iid, out);
}

uint32_t AA_SYSV object_register_callback(const Itf* self, ObjectCallback* callback, const void* context) {
  Object& o = of<Object>(self);
  std::lock_guard<std::mutex> guard(o.lock);
  o.object_callback = callback;
  o.object_context = context;
  return kSuccess;
}

// Those not begun are given up (their callback says SL_RESULT_OPERATION_ABORTED), the others waited for.
void abort_async(Object& o, std::unique_lock<std::mutex>& guard) {
  if (o.state == ObjectState::kRealizingAsync) o.state = ObjectState::kAborted;
  for (ItfState& s : o.itf_states) {
    if (s == ItfState::kAdding) s = ItfState::kAddingAborted;
  }
  o.changed.wait(guard, [&o] {
    return o.state != ObjectState::kAborted && o.state != ObjectState::kRealizing &&
           std::none_of(std::begin(o.itf_states), std::end(o.itf_states), [](ItfState s) { return s == ItfState::kAddingAborted; });
  });
}

void AA_SYSV object_abort(const Itf* self) {
  Object& o = of<Object>(self);
  std::unique_lock<std::mutex> guard(o.lock);
  abort_async(o, guard);
}

void AA_SYSV object_destroy(const Itf* self) {
  const std::shared_ptr<Object> o = self->object->shared_from_this();
  std::unique_lock<std::mutex> guard(o->lock);
  abort_async(*o, guard);
  if (o->state == ObjectState::kDestroying) return;  // by another thread, or by a callback
  if (o->references > 0) {
    log_error("Object::Destroy(%p) for OutputMix ignored; %u players attached", static_cast<const void*>(self), o->references);
    return;
  }
  if (o->cls.object_id == kEngineId) {
    TheEngine& e = the_engine();
    std::lock_guard<std::mutex> engine_guard(e.lock);
    if (e.references > 1) {
      e.references--;
      return;
    }
    e.references = 0;
    e.engine.reset();
    const uint32_t objects = static_cast<Engine&>(*o).objects;
    if (objects > 1) log_error("Object::Destroy(%p) for engine ignored; %u total active objects", static_cast<const void*>(self), objects - 1);
  }
  o->state = ObjectState::kDestroying;
  guard.unlock();
  o->on_destroy();
  unpublish(*o);
}

uint32_t AA_SYSV object_set_priority(const Itf*, int32_t, uint32_t) { return kFeatureUnsupported; }
uint32_t AA_SYSV object_get_priority(const Itf*, int32_t*, uint32_t*) { return kFeatureUnsupported; }
uint32_t AA_SYSV object_set_loss_of_control(const Itf*, int16_t, const InterfaceId* const*, uint32_t) { return kFeatureUnsupported; }

// --- SLDynamicInterfaceManagementItf --------------------------------------------------------------

uint32_t AA_SYSV dynamic_add(const Itf* self, const InterfaceId* iid, uint32_t async) {
  if (!iid) return kParameterInvalid;
  Object& o = of<Object>(self);
  const int number = interface_number(iid);
  uint32_t index = 0;
  const InterfaceSlot* slot = number < 0 ? nullptr : find_slot(o.cls, number, &index);
  if (!slot) return kFeatureUnsupported;
  std::unique_lock<std::mutex> guard(o.lock);
  if (o.itf_states[index] != ItfState::kInitialized) return kPreconditionsViolated;
  if (!async) {
    if (!slot->exposed) return kFeatureUnsupported;
    o.itf_states[index] = ItfState::kAdded;
    return kSuccess;
  }
  o.itf_states[index] = ItfState::kAdding;
  const bool started = run_native_thread("SLES add", [object = o.shared_from_this(), slot, index] {
    std::unique_lock<std::mutex> object_guard(object->lock);
    ItfState& state = object->itf_states[index];
    const uint32_t result = state == ItfState::kAddingAborted ? kOperationAborted : slot->exposed ? kSuccess : kFeatureUnsupported;
    state = result == kSuccess ? ItfState::kAdded : ItfState::kInitialized;
    InterfaceCallback* callback = object->interface_callback;
    void* context = object->interface_context;
    object_guard.unlock();
    object->changed.notify_all();
    if (callback) callback(object->itf(k_DYNAMICINTERFACEMANAGEMENT), context, kAsyncTermination, result, &kInterfaceIds[slot->number]);
  });
  if (started) return kSuccess;
  o.itf_states[index] = ItfState::kInitialized;
  return kResourceError;
}
uint32_t AA_SYSV dynamic_remove(const Itf*, const InterfaceId*) { return kFeatureUnsupported; }
uint32_t AA_SYSV dynamic_resume(const Itf*, const InterfaceId* iid, uint32_t) {
  return iid ? kPreconditionsViolated : kParameterInvalid;
}
uint32_t AA_SYSV dynamic_register_callback(const Itf* self, InterfaceCallback* callback, void* context) {
  Object& o = of<Object>(self);
  std::lock_guard<std::mutex> guard(o.lock);
  o.interface_callback = callback;
  o.interface_context = context;
  return kSuccess;
}

// --- SLAndroidEffectItf, SLAndroidEffectCapabilitiesItf -------------------------------------------

uint32_t AA_SYSV effect_create(const Itf*, const InterfaceId*) {
  log_error("[AnyAndroid] no audio effect on this device");
  return kResourceError;
}
uint32_t AA_SYSV effect_release(const Itf*, const InterfaceId*) { return kParameterInvalid; }
uint32_t AA_SYSV effect_set_enabled(const Itf*, const InterfaceId*, uint32_t) { return kParameterInvalid; }
uint32_t AA_SYSV effect_is_enabled(const Itf*, const InterfaceId*, uint32_t*) { return kParameterInvalid; }
uint32_t AA_SYSV effect_send_command(const Itf*, const InterfaceId*, uint32_t, uint32_t, void*, uint32_t*, void*) {
  return kParameterInvalid;
}

uint32_t AA_SYSV effects_count(const Itf*, uint32_t* count) {
  if (!count) return kParameterInvalid;
  *count = 0;
  return kSuccess;
}
uint32_t AA_SYSV effects_query(const Itf*, uint32_t, const InterfaceId**, const InterfaceId**, char*, uint16_t*) {
  return kParameterInvalid;
}
void* const kEffectCapabilitiesTable[] = {addr(&effects_count), addr(&effects_query)};

// --- SLOutputMixItf -------------------------------------------------------------------------------

constexpr uint32_t kDefaultOutput = 0xFFFFFFFEu, kHeadset = 1;  // SL_DEFAULTDEVICEID_AUDIOOUTPUT, devices.h

uint32_t AA_SYSV mix_get_devices(const Itf*, int32_t* count, uint32_t* ids) {
  if (!count) return kParameterInvalid;
  uint32_t result = kSuccess;
  if (ids) {
    if (*count < 1) {
      result = kBufferInsufficient;
    } else {
      ids[0] = kDefaultOutput;
    }
  }
  *count = 1;
  return result;
}
// The output never changes: the callback has nothing to tell, as in wilhelm.
uint32_t AA_SYSV mix_register_callback(const Itf*, void*, void*) { return kSuccess; }
uint32_t AA_SYSV mix_reroute(const Itf*, int32_t count, const uint32_t* ids) {
  return count == 1 && ids && (ids[0] == kDefaultOutput || ids[0] == kHeadset) ? kSuccess : kParameterInvalid;
}
void* const kOutputMixTable[] = {addr(&mix_get_devices), addr(&mix_register_callback), addr(&mix_reroute)};

constexpr InterfaceSlot kOutputMixInterfaces[] = {
    {k_OBJECT, Kind::kImplicitPrerealize, kObjectTable},
    {k_DYNAMICINTERFACEMANAGEMENT, Kind::kImplicit, kDynamicInterfaceTable},
    {k_OUTPUTMIX, Kind::kImplicit, kOutputMixTable},
    {k_OUTPUTMIXEXT, Kind::kUnavailable, nullptr},
    {k_ENVIRONMENTALREVERB, Kind::kDynamic, nullptr, false},
    {k_EQUALIZER, Kind::kDynamic, nullptr, false},
    {k_PRESETREVERB, Kind::kDynamic, nullptr, false},
    {k_VIRTUALIZER, Kind::kDynamic, nullptr, false},
    {k_VOLUME, Kind::kUnavailable, nullptr},
    {k_BASSBOOST, Kind::kDynamic, nullptr, false},
    {k_VISUALIZATION, Kind::kUnavailable, nullptr},
    {k_ANDROIDEFFECT, Kind::kExplicit, kAndroidEffectTable},
};
const Class kOutputMixClass = {"OutputMix", kOutputMixId, kOutputMixInterfaces};

// --- SLEngineItf ----------------------------------------------------------------------------------

extern const Class kEngineClass;

const Class* class_of(uint32_t object_id) {
  switch (object_id) {
    case kEngineId:
      return &kEngineClass;
    case kAudioPlayerId:
      return &kAudioPlayerClass;
    case kOutputMixId:
      return &kOutputMixClass;
    default:
      return nullptr;
  }
}

uint32_t count_interfaces(const Class& cls, uint32_t* count) {
  if (!count) return kParameterInvalid;
  *count = uint32_t(std::count_if(cls.interfaces.begin(), cls.interfaces.end(),
                                  [](const InterfaceSlot& s) { return s.kind != Kind::kUnavailable; }));
  return kSuccess;
}
uint32_t interface_at(const Class& cls, uint32_t index, const InterfaceId** out) {
  if (!out) return kParameterInvalid;
  *out = nullptr;
  for (const InterfaceSlot& slot : cls.interfaces) {
    if (slot.kind == Kind::kUnavailable || index-- > 0) continue;
    *out = &kInterfaceIds[slot.number];
    return kSuccess;
  }
  return kParameterInvalid;
}

uint32_t AA_SYSV engine_create_device(const Itf*, const Itf**, uint32_t, uint32_t, const InterfaceId* const*, const uint32_t*) {
  return kFeatureUnsupported;
}
uint32_t AA_SYSV engine_create_recorder(const Itf*, const Itf** recorder, const DataSource*, const DataSource*, uint32_t,
                                        const InterfaceId* const*, const uint32_t*) {
  if (!recorder) return kParameterInvalid;
  *recorder = nullptr;
  log_error("[AnyAndroid] CreateAudioRecorder: recording is not implemented");
  return kFeatureUnsupported;
}
uint32_t AA_SYSV engine_create_midi(const Itf*, const Itf**, const DataSource*, const DataSource*, const DataSource*,
                                    const DataSource*, const DataSource*, uint32_t, const InterfaceId* const*, const uint32_t*) {
  return kFeatureUnsupported;
}
uint32_t AA_SYSV engine_create_other(const Itf*, const Itf**, uint32_t, const InterfaceId* const*, const uint32_t*) {
  return kFeatureUnsupported;
}
uint32_t AA_SYSV engine_create_metadata(const Itf*, const Itf**, const DataSource*, uint32_t, const InterfaceId* const*, const uint32_t*) {
  return kFeatureUnsupported;
}
uint32_t AA_SYSV engine_create_extension(const Itf*, const Itf** object, void*, uint32_t, uint32_t, const InterfaceId* const*,
                                         const uint32_t*) {
  if (!object) return kParameterInvalid;
  *object = nullptr;
  return kFeatureUnsupported;
}

uint32_t AA_SYSV engine_create_output_mix(const Itf* self, const Itf** mix, uint32_t count, const InterfaceId* const* ids,
                                          const uint32_t* required) {
  if (!mix) return kParameterInvalid;
  *mix = nullptr;
  uint32_t exposed = 0;
  const uint32_t result = check_interfaces(kOutputMixClass, count, ids, required, &exposed, nullptr);
  if (result != kSuccess) return result;
  auto engine = std::static_pointer_cast<Engine>(self->object->shared_from_this());
  auto object = std::make_shared<Object>(kOutputMixClass, exposed, std::move(engine));
  if (!publish(object)) return kMemoryFailure;
  *mix = &object->itfs[0];
  return kSuccess;
}

uint32_t AA_SYSV engine_count_interfaces(const Itf*, uint32_t object_id, uint32_t* count) {
  if (!count) return kParameterInvalid;
  const Class* cls = class_of(object_id);
  return cls ? count_interfaces(*cls, count) : uint32_t(kFeatureUnsupported);
}
uint32_t AA_SYSV engine_query_interface(const Itf*, uint32_t object_id, uint32_t index, const InterfaceId** out) {
  if (!out) return kParameterInvalid;
  *out = nullptr;
  const Class* cls = class_of(object_id);
  return cls ? interface_at(*cls, index, out) : uint32_t(kFeatureUnsupported);
}

constexpr char kExtension[] = "ANDROID_SDK_LEVEL_37";

uint32_t AA_SYSV engine_count_extensions(const Itf*, uint32_t* count) {
  if (!count) return kParameterInvalid;
  *count = 1;
  return kSuccess;
}
uint32_t AA_SYSV engine_query_extension(const Itf*, uint32_t index, char* name, int16_t* length) {
  if (!length) return kParameterInvalid;
  if (index >= 1) {
    *length = 0;
    return kParameterInvalid;
  }
  const int16_t room = *length;
  *length = int16_t(sizeof kExtension);
  if (!name) return kSuccess;
  if (room <= 0) return kBufferInsufficient;
  if (sizeof kExtension > size_t(room)) {
    std::memcpy(name, kExtension, size_t(room) - 1);
    name[room - 1] = 0;
    return kBufferInsufficient;
  }
  std::memcpy(name, kExtension, sizeof kExtension);
  return kSuccess;
}
uint32_t AA_SYSV engine_has_extension(const Itf*, const char* name, uint32_t* supported) {
  if (!supported) return kParameterInvalid;
  *supported = name && std::strcmp(name, kExtension) == 0;
  return name ? kSuccess : kParameterInvalid;
}

void* const kEngineTable[] = {
    addr(&engine_create_device), addr(&engine_create_device), addr(&create_audio_player), addr(&engine_create_recorder),
    addr(&engine_create_midi), addr(&engine_create_other), addr(&engine_create_other), addr(&engine_create_output_mix),
    addr(&engine_create_metadata), addr(&engine_create_extension), addr(&engine_count_interfaces), addr(&engine_query_interface),
    addr(&engine_count_extensions), addr(&engine_query_extension), addr(&engine_has_extension)};

// OpenMAX AL's engine and video capabilities, which wilhelm's engine also lists: no object of theirs here.
uint32_t AA_SYSV not_implemented(const Itf*) { return kFeatureUnsupported; }
#define AA_SLES_FOUR addr(&not_implemented), addr(&not_implemented), addr(&not_implemented), addr(&not_implemented)
void* const kOpenMaxTable[] = {AA_SLES_FOUR, AA_SLES_FOUR, AA_SLES_FOUR, AA_SLES_FOUR, AA_SLES_FOUR, AA_SLES_FOUR};
#undef AA_SLES_FOUR

constexpr InterfaceSlot kEngineInterfaces[] = {
    {k_OBJECT, Kind::kImplicitPrerealize, kObjectTable},
    {k_DYNAMICINTERFACEMANAGEMENT, Kind::kImplicit, kDynamicInterfaceTable},
    {k_ENGINE, Kind::kImplicit, kEngineTable},
    {k_ENGINECAPABILITIES, Kind::kUnavailable, nullptr},
    {k_THREADSYNC, Kind::kUnavailable, nullptr},
    {k_AUDIOIODEVICECAPABILITIES, Kind::kUnavailable, nullptr},
    {k_AUDIODECODERCAPABILITIES, Kind::kUnavailable, nullptr},
    {k_AUDIOENCODERCAPABILITIES, Kind::kUnavailable, nullptr},
    {k_3DCOMMIT, Kind::kUnavailable, nullptr},
    {k_DEVICEVOLUME, Kind::kUnavailable, nullptr},
    {k_XAENGINE, Kind::kImplicit, kOpenMaxTable},
    {k_ANDROIDEFFECTCAPABILITIES, Kind::kExplicit, kEffectCapabilitiesTable},
    {k_XAVIDEODECODERCAPABILITIES, Kind::kExplicit, kOpenMaxTable},
};
const Class kEngineClass = {"Engine", kEngineId, kEngineInterfaces};

// --- The library's functions ----------------------------------------------------------------------

struct EngineOption {
  uint32_t feature, data;
};

uint32_t AA_SYSV create_engine(const Itf** out, uint32_t option_count, const EngineOption* options, uint32_t count,
                               const InterfaceId* const* ids, const uint32_t* required) {
  if (!out) return kParameterInvalid;
  *out = nullptr;
  if (option_count > 0 && !options) {
    log_error("numOptions=%u and pEngineOptions=NULL", option_count);
    return kParameterInvalid;
  }
  // SL_ENGINEOPTION_THREADSAFE and _LOSSOFCONTROL: the engine is always safe, and never loses control.
  for (uint32_t i = 0; i < option_count; ++i) {
    if (options[i].feature == 1 || options[i].feature == 2) continue;
    log_error("unknown engine option: feature=%u data=%u", options[i].feature, options[i].data);
    return kParameterInvalid;
  }
  uint32_t exposed = 0;
  const uint32_t result = check_interfaces(kEngineClass, count, ids, required, &exposed, nullptr);
  if (result != kSuccess) return result;
  TheEngine& e = the_engine();
  std::unique_lock<std::mutex> guard(e.lock);
  if (!e.engine) {
    e.engine = std::make_shared<Engine>(kEngineClass, exposed, nullptr);
    e.references = 1;
    publish(e.engine);
    *out = &e.engine->itfs[0];
    return kSuccess;
  }
  e.references++;
  const std::shared_ptr<Engine> engine = e.engine;
  guard.unlock();
  std::lock_guard<std::mutex> engine_guard(engine->lock);
  for (uint32_t i = 0; i < kEngineClass.interfaces.size(); ++i) {
    if ((exposed >> i & 1) && engine->itf_states[i] == ItfState::kInitialized) engine->itf_states[i] = ItfState::kExposed;
  }
  *out = &engine->itfs[0];
  return kSuccess;
}
uint32_t AA_SYSV query_count(uint32_t* count) { return count_interfaces(kEngineClass, count); }
uint32_t AA_SYSV query_interface(uint32_t index, const InterfaceId** out) { return interface_at(kEngineClass, index, out); }

// SL_IID_*: variables that point to the identifiers.
const InterfaceId* exported_ids[] = {
#define X(name, ...) &kInterfaceIds[k_##name],
    AA_SLES_INTERFACES(X)
#undef X
};

}  // namespace

void* const kObjectTable[10] = {
    addr(&object_realize), addr(&object_resume), addr(&object_get_state), addr(&object_get_interface),
    addr(&object_register_callback), addr(&object_abort), addr(&object_destroy), addr(&object_set_priority),
    addr(&object_get_priority), addr(&object_set_loss_of_control)};
void* const kDynamicInterfaceTable[4] = {addr(&dynamic_add), addr(&dynamic_remove), addr(&dynamic_resume),
                                         addr(&dynamic_register_callback)};
void* const kAndroidEffectTable[5] = {addr(&effect_create), addr(&effect_release), addr(&effect_set_enabled),
                                      addr(&effect_is_enabled), addr(&effect_send_command)};

}  // namespace aa::bridge::sles

namespace aa::bridge {

void* opensles_symbol(std::string_view name) {
  using namespace sles;
  static const auto* symbols = [] {
    auto* s = new std::unordered_map<std::string_view, void*>{
        {"slCreateEngine", addr(&create_engine)},
        {"slQueryNumSupportedEngineInterfaces", addr(&query_count)},
        {"slQuerySupportedEngineInterfaces", addr(&query_interface)},
    };
#define X(name, ...) s->emplace("SL_IID_" #name, &exported_ids[k_##name]);
    AA_SLES_INTERFACES(X)
#undef X
    for (const char* internal : {"SL_IID_OUTPUTMIXEXT", "SL_IID_XAENGINE", "SL_IID_XAVIDEODECODERCAPABILITIES"}) s->erase(internal);
    return s;
  }();
  const auto it = symbols->find(name);
  return it == symbols->end() ? nullptr : it->second;
}

}  // namespace aa::bridge
