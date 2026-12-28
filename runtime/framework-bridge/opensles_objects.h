#pragma once
// The objects of libOpenSLES.so (OpenSL ES 1.0.1 with Android's extensions), after frameworks/wilhelm at
// android-17.0.0_r1. An object is a table of functions per interface; what the application holds, an
// SLxxxItf, is the address of a word that points to that table (Itf below). Each class lists its
// interfaces in wilhelm's order (classes.cpp, MPH_to.c), which the Query functions show.
#include <condition_variable>
#include <cstdint>
#include <memory>
#include <mutex>
#include <span>

#include "elf/elf_loader.h"  // AA_SYSV

namespace aa::bridge::sles {

// SLresult.
enum Result : uint32_t {
  kSuccess = 0,
  kPreconditionsViolated = 1,
  kParameterInvalid = 2,
  kMemoryFailure = 3,
  kResourceError = 4,
  kBufferInsufficient = 7,
  kContentUnsupported = 9,
  kFeatureUnsupported = 12,
  kInternalError = 13,
  kOperationAborted = 15,
};

// SLInterfaceID_: compared by content.
struct InterfaceId {
  uint32_t time_low;
  uint16_t time_mid, time_hi_and_version, clock_seq;
  uint8_t node[6];
};

// The interfaces, by wilhelm's numbers (MPH.h) as far as SL_IID_* goes, with their GUID
// (OpenSLES_IID.cpp). OUTPUTMIXEXT and OpenMAX AL's two are not exported.
#define AA_SLES_INTERFACES(X) \
  X(3DCOMMIT, 0x3564ad80, 0xdd0f, 0x11db, 0x9e19, 0x00, 0x02, 0xa5, 0xd5, 0xc5, 0x1b) \
  X(3DDOPPLER, 0xb45c9a80, 0xddd2, 0x11db, 0xb028, 0x00, 0x02, 0xa5, 0xd5, 0xc5, 0x1b) \
  X(3DGROUPING, 0xebe844e0, 0xddd2, 0x11db, 0xb510, 0x00, 0x02, 0xa5, 0xd5, 0xc5, 0x1b) \
  X(3DLOCATION, 0x2b878020, 0xddd3, 0x11db, 0x8a01, 0x00, 0x02, 0xa5, 0xd5, 0xc5, 0x1b) \
  X(3DMACROSCOPIC, 0x5089aec0, 0xddd3, 0x11db, 0x9ad3, 0x00, 0x02, 0xa5, 0xd5, 0xc5, 0x1b) \
  X(3DSOURCE, 0x70bc7b00, 0xddd3, 0x11db, 0xa873, 0x00, 0x02, 0xa5, 0xd5, 0xc5, 0x1b) \
  X(AUDIODECODERCAPABILITIES, 0x3fe5a3a0, 0xfcc6, 0x11db, 0x94ac, 0x00, 0x02, 0xa5, 0xd5, 0xc5, 0x1b) \
  X(AUDIOENCODER, 0xd7d5af7a, 0x351c, 0x41a6, 0x94ec, 0x1a, 0xc9, 0x5c, 0x71, 0x82, 0x2c) \
  X(AUDIOENCODERCAPABILITIES, 0x0f52a340, 0xfcd1, 0x11db, 0xa993, 0x00, 0x02, 0xa5, 0xd5, 0xc5, 0x1b) \
  X(AUDIOIODEVICECAPABILITIES, 0xb2564dc0, 0xddd3, 0x11db, 0xbd62, 0x00, 0x02, 0xa5, 0xd5, 0xc5, 0x1b) \
  X(BASSBOOST, 0x0634f220, 0xddd4, 0x11db, 0xa0fc, 0x00, 0x02, 0xa5, 0xd5, 0xc5, 0x1b) \
  X(BUFFERQUEUE, 0x2bc99cc0, 0xddd4, 0x11db, 0x8d99, 0x00, 0x02, 0xa5, 0xd5, 0xc5, 0x1b) \
  X(DEVICEVOLUME, 0xe1634760, 0xf3e2, 0x11db, 0x9ca9, 0x00, 0x02, 0xa5, 0xd5, 0xc5, 0x1b) \
  X(DYNAMICINTERFACEMANAGEMENT, 0x63936540, 0xf775, 0x11db, 0x9cc4, 0x00, 0x02, 0xa5, 0xd5, 0xc5, 0x1b) \
  X(DYNAMICSOURCE, 0xc55cc100, 0x038b, 0x11dc, 0xbb45, 0x00, 0x02, 0xa5, 0xd5, 0xc5, 0x1b) \
  X(EFFECTSEND, 0x56e7d200, 0xddd4, 0x11db, 0xaefb, 0x00, 0x02, 0xa5, 0xd5, 0xc5, 0x1b) \
  X(ENGINE, 0x8d97c260, 0xddd4, 0x11db, 0x958f, 0x00, 0x02, 0xa5, 0xd5, 0xc5, 0x1b) \
  X(ENGINECAPABILITIES, 0x8320d0a0, 0xddd5, 0x11db, 0xa1b1, 0x00, 0x02, 0xa5, 0xd5, 0xc5, 0x1b) \
  X(ENVIRONMENTALREVERB, 0xc2e5d5f0, 0x94bd, 0x4763, 0x9cac, 0x4e, 0x23, 0x4d, 0x6, 0x83, 0x9e) \
  X(EQUALIZER, 0x0bed4300, 0xddd6, 0x11db, 0x8f34, 0x00, 0x02, 0xa5, 0xd5, 0xc5, 0x1b) \
  X(LED, 0x2cc1cd80, 0xddd6, 0x11db, 0x807e, 0x00, 0x02, 0xa5, 0xd5, 0xc5, 0x1b) \
  X(METADATAEXTRACTION, 0xaa5b1f80, 0xddd6, 0x11db, 0xac8e, 0x00, 0x02, 0xa5, 0xd5, 0xc5, 0x1b) \
  X(METADATATRAVERSAL, 0xc43662c0, 0xddd6, 0x11db, 0xa7ab, 0x00, 0x02, 0xa5, 0xd5, 0xc5, 0x1b) \
  X(MIDIMESSAGE, 0xddf4a820, 0xddd6, 0x11db, 0xb174, 0x00, 0x02, 0xa5, 0xd5, 0xc5, 0x1b) \
  X(MIDIMUTESOLO, 0x039eaf80, 0xddd7, 0x11db, 0x9a02, 0x00, 0x02, 0xa5, 0xd5, 0xc5, 0x1b) \
  X(MIDITEMPO, 0x1f347400, 0xddd7, 0x11db, 0xa7ce, 0x00, 0x02, 0xa5, 0xd5, 0xc5, 0x1b) \
  X(MIDITIME, 0x3da51de0, 0xddd7, 0x11db, 0xaf70, 0x00, 0x02, 0xa5, 0xd5, 0xc5, 0x1b) \
  X(MUTESOLO, 0x5a28ebe0, 0xddd7, 0x11db, 0x8220, 0x00, 0x02, 0xa5, 0xd5, 0xc5, 0x1b) \
  X(NULL, 0xec7178ec, 0xe5e1, 0x4432, 0xa3f4, 0x46, 0x57, 0xe6, 0x79, 0x52, 0x10) \
  X(OBJECT, 0x79216360, 0xddd7, 0x11db, 0xac16, 0x00, 0x02, 0xa5, 0xd5, 0xc5, 0x1b) \
  X(OUTPUTMIX, 0x97750f60, 0xddd7, 0x11db, 0x92b1, 0x00, 0x02, 0xa5, 0xd5, 0xc5, 0x1b) \
  X(PITCH, 0xc7e8ee00, 0xddd7, 0x11db, 0xa42c, 0x00, 0x02, 0xa5, 0xd5, 0xc5, 0x1b) \
  X(PLAY, 0xef0bd9c0, 0xddd7, 0x11db, 0xbf49, 0x00, 0x02, 0xa5, 0xd5, 0xc5, 0x1b) \
  X(PLAYBACKRATE, 0x2e3b2a40, 0xddda, 0x11db, 0xa349, 0x00, 0x02, 0xa5, 0xd5, 0xc5, 0x1b) \
  X(PREFETCHSTATUS, 0x2a41ee80, 0xddd8, 0x11db, 0xa41f, 0x00, 0x02, 0xa5, 0xd5, 0xc5, 0x1b) \
  X(PRESETREVERB, 0x47382d60, 0xddd8, 0x11db, 0xbf3a, 0x00, 0x02, 0xa5, 0xd5, 0xc5, 0x1b) \
  X(RATEPITCH, 0x61b62e60, 0xddda, 0x11db, 0x9eb8, 0x00, 0x02, 0xa5, 0xd5, 0xc5, 0x1b) \
  X(RECORD, 0xc5657aa0, 0xdddb, 0x11db, 0x82f7, 0x00, 0x02, 0xa5, 0xd5, 0xc5, 0x1b) \
  X(SEEK, 0xd43135a0, 0xdddc, 0x11db, 0xb458, 0x00, 0x02, 0xa5, 0xd5, 0xc5, 0x1b) \
  X(THREADSYNC, 0xf6ac6b40, 0xdddc, 0x11db, 0xa62e, 0x00, 0x02, 0xa5, 0xd5, 0xc5, 0x1b) \
  X(VIBRA, 0x169a8d60, 0xdddd, 0x11db, 0x923d, 0x00, 0x02, 0xa5, 0xd5, 0xc5, 0x1b) \
  X(VIRTUALIZER, 0x37cc2c00, 0xdddd, 0x11db, 0x8577, 0x00, 0x02, 0xa5, 0xd5, 0xc5, 0x1b) \
  X(VISUALIZATION, 0xe46b26a0, 0xdddd, 0x11db, 0x8afd, 0x00, 0x02, 0xa5, 0xd5, 0xc5, 0x1b) \
  X(VOLUME, 0x09e8ede0, 0xddde, 0x11db, 0xb4f6, 0x00, 0x02, 0xa5, 0xd5, 0xc5, 0x1b) \
  X(OUTPUTMIXEXT, 0xfe5cce00, 0x57bb, 0x11df, 0x951c, 0x00, 0x02, 0xa5, 0xd5, 0xc5, 0x1b) \
  X(ANDROIDEFFECT, 0xae12da60, 0x99ac, 0x11df, 0xb456, 0x00, 0x02, 0xa5, 0xd5, 0xc5, 0x1b) \
  X(ANDROIDEFFECTCAPABILITIES, 0x6a4f6d60, 0xb5e6, 0x11df, 0xbb3b, 0x00, 0x02, 0xa5, 0xd5, 0xc5, 0x1b) \
  X(ANDROIDEFFECTSEND, 0x7be462c0, 0xbc43, 0x11df, 0x8670, 0x00, 0x02, 0xa5, 0xd5, 0xc5, 0x1b) \
  X(ANDROIDCONFIGURATION, 0x89f6a7e0, 0xbeac, 0x11df, 0x8b5c, 0x00, 0x02, 0xa5, 0xd5, 0xc5, 0x1b) \
  X(ANDROIDSIMPLEBUFFERQUEUE, 0x198e4940, 0xc5d7, 0x11df, 0xa2a6, 0x00, 0x02, 0xa5, 0xd5, 0xc5, 0x1b) \
  X(ANDROIDBUFFERQUEUESOURCE, 0x7fc1a460, 0xeec1, 0x11df, 0xa306, 0x00, 0x02, 0xa5, 0xd5, 0xc5, 0x1b) \
  X(XAENGINE, 0x45c58f40, 0xdf04, 0x11db, 0x9e76, 0x00, 0x02, 0xa5, 0xd5, 0xc5, 0x1b) \
  X(XAVIDEODECODERCAPABILITIES, 0xd18cb200, 0xe616, 0x11dc, 0xab01, 0x00, 0x02, 0xa5, 0xd5, 0xc5, 0x1b) \
  X(ANDROIDACOUSTICECHOCANCELLATION, 0x7b491460, 0x8d4d, 0x11e0, 0xbd61, 0x00, 0x02, 0xa5, 0xd5, 0xc5, 0x1b) \
  X(ANDROIDAUTOMATICGAINCONTROL, 0x0a8abfe0, 0x654c, 0x11e0, 0xba26, 0x00, 0x02, 0xa5, 0xd5, 0xc5, 0x1b) \
  X(ANDROIDNOISESUPPRESSION, 0x58b4b260, 0x8e06, 0x11e0, 0xaa8e, 0x00, 0x02, 0xa5, 0xd5, 0xc5, 0x1b)

enum InterfaceNumber : int {
#define X(name, ...) k_##name,
  AA_SLES_INTERFACES(X)
#undef X
      kInterfaceNumbers
};
// Its number, or -1; kInterfaceIds[number] is what the Query functions give.
int interface_number(const InterfaceId* id);
extern const InterfaceId kInterfaceIds[kInterfaceNumbers];

struct Object;
struct Itf {
  const void* table = nullptr;  // void*[]: the functions, in the header's order
  Object* object = nullptr;
};

// When an interface may be had (interfaces.h).
enum class Kind : uint8_t { kImplicit, kImplicitPrerealize, kExplicit, kExplicitPrerealize, kDynamic, kUnavailable };
struct InterfaceSlot {
  int number;
  Kind kind;
  const void* table;     // null: not implemented by wilhelm either, never exposed
  bool exposed = true;   // false: an effect's, which a device without that effect does not expose
};
struct Class {
  const char* name;
  uint32_t object_id;  // SL_OBJECTID_*
  std::span<const InterfaceSlot> interfaces;
};
const InterfaceSlot* find_slot(const Class& cls, int number, uint32_t* index);

// SL_OBJECT_STATE_*, then the ones in between, which GetState shows as UNREALIZED.
enum class ObjectState : uint8_t { kUnrealized = 1, kRealized = 2, kSuspended = 3, kRealizing, kRealizingAsync, kAborted, kDestroying };
enum class ItfState : uint8_t { kUninitialized, kInitialized, kExposed, kAdding, kAddingAborted, kAdded };

constexpr uint32_t kMaxInterfaces = 32;
constexpr uint32_t kEngineId = 0x1001, kAudioPlayerId = 0x1004, kAudioRecorderId = 0x1005, kOutputMixId = 0x1009;

using ObjectCallback = void AA_SYSV(const Itf*, const void* context, uint32_t event, uint32_t result, uint32_t param, void* itf);
using InterfaceCallback = void AA_SYSV(const Itf*, void* context, uint32_t event, uint32_t result, const InterfaceId* iid);

struct Engine;

// Alive from its creation to Destroy, and a little longer for a callback that destroys its own object.
struct Object : std::enable_shared_from_this<Object> {
  Object(const Class& class_of, uint32_t exposed_mask, std::shared_ptr<Engine> of);
  virtual ~Object() = default;
  Object(const Object&) = delete;
  Object& operator=(const Object&) = delete;

  // Called with the lock.
  virtual uint32_t realize() { return kSuccess; }
  // Whether GetInterface refuses an interface this object has, for a reason of its own.
  virtual bool refuses(int) const { return false; }
  // Called without the lock, once: after it no callback of the application starts, but one of
  // SL_PLAYEVENT_HEADATEND may still run, as in wilhelm, and the one it was called from.
  virtual void on_destroy() {}

  // An interface that was asked for and that the object has.
  bool has(int number) const;
  Itf* itf(int number);

  const Class& cls;
  const std::shared_ptr<Engine> engine;  // null: this is the engine
  std::mutex lock;
  std::condition_variable changed;  // an asynchronous operation ended
  ObjectState state = ObjectState::kUnrealized;
  ItfState itf_states[kMaxInterfaces] = {};
  Itf itfs[kMaxInterfaces];
  uint32_t references = 0;  // the players of an output mix
  ObjectCallback* object_callback = nullptr;
  const void* object_context = nullptr;
  InterfaceCallback* interface_callback = nullptr;
  void* interface_context = nullptr;
  std::shared_ptr<Object> self;  // what the application holds
};

// The engine: at most 32 objects, itself among them.
struct Engine : Object {
  using Object::Object;
  uint32_t objects = 1;  // guarded by its lock
};

// The object of an interface's `self`.
template <typename T>
T& of(const Itf* self) {
  return static_cast<T&>(*self->object);
}

// Which interfaces an object is created with (checkInterfaces).
uint32_t check_interfaces(const Class& cls, uint32_t count, const InterfaceId* const* ids, const uint32_t* required,
                          uint32_t* exposed_mask, uint32_t* required_mask);
// Counts the object among the engine's and gives it to the application; false: too many objects.
bool publish(const std::shared_ptr<Object>& object);
// The opposite; the object lives as long as someone else holds it.
void unpublish(Object& object);

// A log line of libOpenSLES (ANDROID_LOG_ERROR, _INFO).
[[gnu::format(printf, 1, 2)]] void log_error(const char* format, ...);
[[gnu::format(printf, 1, 2)]] void log_info(const char* format, ...);

template <typename Fn>
void* addr(Fn* fn) {
  return reinterpret_cast<void*>(fn);
}

// SL_IID_OBJECT and SL_IID_DYNAMICINTERFACEMANAGEMENT, the same for every class.
extern void* const kObjectTable[10];
extern void* const kDynamicInterfaceTable[4];
// SL_IID_ANDROIDEFFECT, of a player or an output mix, on a device without effects.
extern void* const kAndroidEffectTable[5];

// opensles_player.cpp. The arguments are the application's (SLDataSource, SLDataSink).
extern const Class kAudioPlayerClass;
struct DataSource {
  const void *locator, *format;
};
uint32_t AA_SYSV create_audio_player(const Itf* self, const Itf** player, const DataSource* source, const DataSource* sink,
                                     uint32_t count, const InterfaceId* const* ids, const uint32_t* required);
// opensles_recorder.cpp.
extern const Class kAudioRecorderClass;
uint32_t AA_SYSV create_audio_recorder(const Itf* self, const Itf** recorder, const DataSource* source, const DataSource* sink,
                                       uint32_t count, const InterfaceId* const* ids, const uint32_t* required);

}  // namespace aa::bridge::sles
