// OpenSL ES as an application's library uses it (test_native_audio.cpp), on x86_64 and on arm64: the
// API is declared here from SLES/OpenSLES.h and OpenSLES_Android*.h (frameworks/wilhelm,
// android-17.0.0_r1), as tables of functions called by their address. Each function returns 0, or the
// line of the first check that failed; what was really heard is the test's to look at.
#include <stddef.h>
#include <stdint.h>

#define CHECK(c) do { if (!(c)) return __LINE__; } while (0)

extern int usleep(unsigned);
extern int pthread_create(long*, const void*, void* (*)(void*), void*);
extern int pthread_join(long, void**);
extern long pthread_self(void);
extern void* memset(void*, int, size_t);
extern int strcmp(const char*, const char*);

typedef uint32_t R;
typedef const void* Id;
extern const Id SL_IID_ENGINE, SL_IID_PLAY, SL_IID_VOLUME, SL_IID_BUFFERQUEUE, SL_IID_ANDROIDSIMPLEBUFFERQUEUE, SL_IID_MUTESOLO,
    SL_IID_EFFECTSEND, SL_IID_PLAYBACKRATE, SL_IID_PREFETCHSTATUS, SL_IID_SEEK, SL_IID_ANDROIDCONFIGURATION, SL_IID_EQUALIZER,
    SL_IID_RECORD, SL_IID_AUDIOENCODER, SL_IID_ANDROIDACOUSTICECHOCANCELLATION, SL_IID_OUTPUTMIX, SL_IID_DYNAMICINTERFACEMANAGEMENT, SL_IID_NULL, SL_IID_OBJECT, SL_IID_ANDROIDEFFECTCAPABILITIES;

#define ITF(name) typedef const struct name##_* const* name; struct name##_
ITF(Object) {
  R (*Realize)(Object, R async);
  R (*Resume)(Object, R async);
  R (*GetState)(Object, R*);
  R (*GetInterface)(Object, Id, void*);
  R (*RegisterCallback)(Object, void (*)(Object, const void*, R event, R result, R param, void*), void*);
  void (*AbortAsyncOperation)(Object);
  void (*Destroy)(Object);
  R (*SetPriority)(Object, int32_t, R);
  R (*GetPriority)(Object, int32_t*, R*);
  R (*SetLossOfControlInterfaces)(Object, int16_t, const Id*, R);
};
struct Data { void *locator, *format; };
struct Queue { R type, buffers; };
struct Mix { R type; Object mix; };
struct Pcm { R type, channels, rate, bits, container, mask, endianness, representation; };
ITF(Engine) {
  void *CreateLEDDevice, *CreateVibraDevice;
  R (*CreateAudioPlayer)(Engine, Object*, struct Data*, struct Data*, R, const Id*, const R*);
  R (*CreateAudioRecorder)(Engine, Object*, struct Data*, struct Data*, R, const Id*, const R*);
  R (*CreateMidiPlayer)(Engine, Object*, void*, void*, void*, void*, void*, R, const Id*, const R*);
  R (*CreateListener)(Engine, Object*, R, const Id*, const R*);
  R (*Create3DGroup)(Engine, Object*, R, const Id*, const R*);
  R (*CreateOutputMix)(Engine, Object*, R, const Id*, const R*);
  R (*CreateMetadataExtractor)(Engine, Object*, void*, R, const Id*, const R*);
  R (*CreateExtensionObject)(Engine, Object*, void*, R, R, const Id*, const R*);
  R (*QueryNumSupportedInterfaces)(Engine, R, R*);
  R (*QuerySupportedInterfaces)(Engine, R, R, Id*);
  R (*QueryNumSupportedExtensions)(Engine, R*);
  R (*QuerySupportedExtension)(Engine, R, char*, int16_t*);
  R (*IsExtensionSupported)(Engine, const char*, R*);
};
ITF(Play) {
  R (*SetPlayState)(Play, R);
  R (*GetPlayState)(Play, R*);
  R (*GetDuration)(Play, R*);
  R (*GetPosition)(Play, R*);
  R (*RegisterCallback)(Play, void (*)(Play, void*, R), void*);
  R (*SetCallbackEventsMask)(Play, R);
  R (*GetCallbackEventsMask)(Play, R*);
  R (*SetMarkerPosition)(Play, R);
  R (*ClearMarkerPosition)(Play);
  R (*GetMarkerPosition)(Play, R*);
  R (*SetPositionUpdatePeriod)(Play, R);
  R (*GetPositionUpdatePeriod)(Play, R*);
};
ITF(Record) {
  R (*SetRecordState)(Record, R);
  R (*GetRecordState)(Record, R*);
  R (*SetDurationLimit)(Record, R);
  R (*GetPosition)(Record, R*);
  R (*RegisterCallback)(Record, void (*)(Record, void*, R), void*);
  R (*SetCallbackEventsMask)(Record, R);
  R (*GetCallbackEventsMask)(Record, R*);
  R (*SetMarkerPosition)(Record, R);
  R (*ClearMarkerPosition)(Record);
  R (*GetMarkerPosition)(Record, R*);
  R (*SetPositionUpdatePeriod)(Record, R);
  R (*GetPositionUpdatePeriod)(Record, R*);
};
struct EncoderSettings { R values[12]; };
ITF(Encoder) {
  R (*SetEncoderSettings)(Encoder, struct EncoderSettings*);
  R (*GetEncoderSettings)(Encoder, struct EncoderSettings*);
};
struct QueueState { R count, index; };
ITF(BufferQueue) {
  R (*Enqueue)(BufferQueue, const void*, R);
  R (*Clear)(BufferQueue);
  R (*GetState)(BufferQueue, struct QueueState*);
  R (*RegisterCallback)(BufferQueue, void (*)(BufferQueue, void*), void*);
};
ITF(Volume) {
  R (*SetVolumeLevel)(Volume, int16_t);
  R (*GetVolumeLevel)(Volume, int16_t*);
  R (*GetMaxVolumeLevel)(Volume, int16_t*);
  R (*SetMute)(Volume, R);
  R (*GetMute)(Volume, R*);
  R (*EnableStereoPosition)(Volume, R);
  R (*IsEnabledStereoPosition)(Volume, R*);
  R (*SetStereoPosition)(Volume, int16_t);
  R (*GetStereoPosition)(Volume, int16_t*);
};
ITF(MuteSolo) {
  R (*SetChannelMute)(MuteSolo, uint8_t, R);
  R (*GetChannelMute)(MuteSolo, uint8_t, R*);
  R (*SetChannelSolo)(MuteSolo, uint8_t, R);
  R (*GetChannelSolo)(MuteSolo, uint8_t, R*);
  R (*GetNumChannels)(MuteSolo, uint8_t*);
};
ITF(EffectSend) {
  R (*EnableEffectSend)(EffectSend, const void*, R, int16_t);
  R (*IsEnabled)(EffectSend, const void*, R*);
  R (*SetDirectLevel)(EffectSend, int16_t);
  R (*GetDirectLevel)(EffectSend, int16_t*);
  R (*SetSendLevel)(EffectSend, const void*, int16_t);
  R (*GetSendLevel)(EffectSend, const void*, int16_t*);
};
ITF(PlaybackRate) {
  R (*SetRate)(PlaybackRate, int16_t);
  R (*GetRate)(PlaybackRate, int16_t*);
  R (*SetPropertyConstraints)(PlaybackRate, R);
  R (*GetProperties)(PlaybackRate, R*);
  R (*GetCapabilitiesOfRate)(PlaybackRate, int16_t, R*);
  R (*GetRateRange)(PlaybackRate, uint8_t, int16_t*, int16_t*, int16_t*, R*);
};
ITF(Prefetch) {
  R (*GetPrefetchStatus)(Prefetch, R*);
  R (*GetFillLevel)(Prefetch, int16_t*);
};
ITF(Seek) {
  R (*SetPosition)(Seek, R, R);
  R (*SetLoop)(Seek, R, R, R);
  R (*GetLoop)(Seek, R*, R*, R*);
};
ITF(Configuration) {
  R (*SetConfiguration)(Configuration, const char*, const void*, R);
  R (*GetConfiguration)(Configuration, const char*, R*, void*);
  R (*AcquireJavaProxy)(Configuration, R, void**);
  R (*ReleaseJavaProxy)(Configuration, R);
};
ITF(OutputMix) {
  R (*GetDestinationOutputDeviceIDs)(OutputMix, int32_t*, R*);
  void* RegisterDeviceChangeCallback;
  R (*ReRoute)(OutputMix, int32_t, R*);
};
ITF(Dynamic) {
  R (*AddInterface)(Dynamic, Id, R async);
  R (*RemoveInterface)(Dynamic, Id);
  R (*ResumeInterface)(Dynamic, Id, R);
  R (*RegisterCallback)(Dynamic, void (*)(Dynamic, void*, R, R, Id), void*);
};
ITF(EffectCapabilities) {
  R (*QueryNumEffects)(EffectCapabilities, R*);
};
extern R slCreateEngine(Object*, R, const void*, R, const Id*, const R*);
extern R slQueryNumSupportedEngineInterfaces(R*);
extern R slQuerySupportedEngineInterfaces(R, Id*);

enum { OK, PRECONDITIONS, PARAMETER, MEMORY, RESOURCE, INSUFFICIENT = 7, CONTENT = 9, UNSUPPORTED = 12 };
enum { STOPPED = 1, PAUSED, PLAYING };
enum { AT_END = 1, AT_MARKER = 2, AT_NEW_POSITION = 4 };
enum { PCM = 2, PCM_EX = 4, SIMPLE_QUEUE = 0x800007BD };

#define GET(p) __atomic_load_n(&(p), __ATOMIC_ACQUIRE)
#define SET(p, v) __atomic_store_n(&(p), (v), __ATOMIC_RELEASE)
// Waits up to 10 s.
#define WAIT(c) do { int left = 5000; while (!(c) && --left) usleep(2000); CHECK(c); } while (0)

// 440 Hz, a sample at a time: x(n+1) = 2 cos(w) x(n) - x(n-1).
struct Sine { double x, before, twice_cos; };
static void sine_start(struct Sine* s, int rate, double amplitude) {
  const double w = 2 * 3.14159265358979323846 * 440 / rate, w2 = w * w;
  const double sine = w * (1 - w2 / 6 * (1 - w2 / 20 * (1 - w2 / 42 * (1 - w2 / 72))));
  s->twice_cos = 2 * (1 - w2 / 2 * (1 - w2 / 12 * (1 - w2 / 30 * (1 - w2 / 56 * (1 - w2 / 90)))));
  s->x = 0;
  s->before = -amplitude * sine;
}
static double sine_next(struct Sine* s) {
  const double x = s->x;
  s->x = s->twice_cos * x - s->before;
  s->before = x;
  return x;
}

struct Sound {
  Object engine, mix, player;
  Engine e;
  Play play;
  BufferQueue queue;
};

static int open_engine(struct Sound* s) {
  memset(s, 0, sizeof *s);
  CHECK(slCreateEngine(&s->engine, 0, NULL, 0, NULL, NULL) == OK);
  CHECK((*s->engine)->Realize(s->engine, 0) == OK);
  CHECK((*s->engine)->GetInterface(s->engine, SL_IID_ENGINE, &s->e) == OK);
  CHECK((*s->e)->CreateOutputMix(s->e, &s->mix, 0, NULL, NULL) == OK);
  CHECK((*s->mix)->Realize(s->mix, 0) == OK);
  return 0;
}
static R create(struct Sound* s, struct Pcm* pcm, R buffers, R count, const Id* ids, const R* required) {
  struct Queue from = {SIMPLE_QUEUE, buffers};
  struct Mix to = {4, s->mix};
  struct Data source = {&from, pcm}, sink = {&to, NULL};
  return (*s->e)->CreateAudioPlayer(s->e, &s->player, &source, &sink, count, ids, required);
}
static int open_player(struct Sound* s, struct Pcm* pcm, R buffers, R count, const Id* ids) {
  const R required[] = {1, 1, 1, 1, 1, 1, 1, 1};
  int failed = open_engine(s);
  if (failed) return failed;
  CHECK(create(s, pcm, buffers, count, ids, required) == OK);
  CHECK((*s->player)->Realize(s->player, 0) == OK);
  CHECK((*s->player)->GetInterface(s->player, SL_IID_PLAY, &s->play) == OK);
  CHECK((*s->player)->GetInterface(s->player, SL_IID_ANDROIDSIMPLEBUFFERQUEUE, &s->queue) == OK);
  return 0;
}
static void close_all(struct Sound* s) {
  if (s->player) (*s->player)->Destroy(s->player);
  (*s->mix)->Destroy(s->mix);
  (*s->engine)->Destroy(s->engine);
}

static struct Pcm pcm16(int channels, int rate) {
  struct Pcm p = {PCM, channels, rate * 1000, 16, 16, 0, 2, 0};
  return p;
}

// --- A tone by the queue's callback, in any format ---------------------------------------------------

struct Tone {
  struct Sine sine;
  struct Pcm pcm;
  uint8_t buffers[3][480 * 8 * 4];
  int next, left, ends, other_thread;  // left: frames still to enqueue
  long thread;
  Play play;
};

static int fill(struct Tone* t, uint8_t* out) {
  const int frames = t->left < 480 ? t->left : 480, bytes = t->pcm.container / 8;
  t->left -= frames;
  for (int i = 0; i < frames; i++) {
    const double x = sine_next(&t->sine);
    for (R c = 0; c < t->pcm.channels; c++, out += bytes) {
      union { float f; int32_t i; } v;
      if (t->pcm.representation == 3) v.f = (float)x;
      else if (bytes == 1) v.i = (int32_t)(x * 127) + 128;
      else v.i = (int32_t)(x * (double)((1ll << (bytes * 8 - 1)) - 1));
      for (int b = 0; b < bytes; b++) out[b] = (uint8_t)(v.i >> (8 * b));
    }
  }
  return frames * bytes * (int)t->pcm.channels;
}
static void tone_more(BufferQueue queue, void* context) {
  struct Tone* t = context;
  if (pthread_self() != t->thread) t->other_thread = 1;
  if (t->left == 0) return;
  uint8_t* buffer = t->buffers[t->next];
  t->next = (t->next + 1) % 3;
  (*queue)->Enqueue(queue, buffer, fill(t, buffer));
}
static void tone_event(Play play, void* context, R event) {
  struct Tone* t = context;
  if (event == AT_END && play == t->play) SET(t->ends, GET(t->ends) + 1);
}

static struct Tone tone;
// 440 Hz at half the scale: `frames` frames of `container` bits (representation as PCM_EX has it, 0 for PCM).
int tone_by_queue(int rate, int channels, int container, int representation, int frames) {
  struct Sound s;
  struct Tone* t = &tone;
  memset(t, 0, sizeof *t);
  t->pcm = pcm16(channels, rate);
  t->pcm.bits = t->pcm.container = container;
  t->pcm.representation = representation;
  if (representation) t->pcm.type = PCM_EX;
  const Id ids[] = {SL_IID_ANDROIDSIMPLEBUFFERQUEUE};
  int failed = open_player(&s, &t->pcm, 2, 1, ids);
  if (failed) return failed;
  sine_start(&t->sine, rate, 0.5);
  t->left = frames;
  t->thread = pthread_self();
  t->play = s.play;
  CHECK((*s.queue)->RegisterCallback(s.queue, tone_more, t) == OK);
  CHECK((*s.play)->RegisterCallback(s.play, tone_event, t) == OK);
  CHECK((*s.play)->SetCallbackEventsMask(s.play, AT_END) == OK);
  tone_more(s.queue, t);
  tone_more(s.queue, t);
  CHECK((*s.play)->SetPlayState(s.play, PLAYING) == OK);
  WAIT(GET(t->ends) >= 1);
  CHECK(t->ends == 1 && t->left == 0 && t->other_thread == 1);
  struct QueueState state;
  CHECK((*s.queue)->GetState(s.queue, &state) == OK);
  CHECK(state.count == 0 && state.index == (R)((frames + 479) / 480));
  R play_state, position;
  CHECK((*s.play)->GetPlayState(s.play, &play_state) == OK && play_state == PLAYING);
  CHECK((*s.play)->GetPosition(s.play, &position) == OK && position == 0);  // the track is stopped
  usleep(150000);  // what the track still holds
  close_all(&s);
  return 0;
}

// --- What is refused, and how -------------------------------------------------------------------------

static R refused(struct Sound* s, R channels, R rate, R bits, R container, R mask, R endianness, int representation) {
  struct Pcm p = {representation < 0 ? PCM : PCM_EX, channels, rate, bits, container, mask, endianness, (R)representation};
  const R result = create(s, &p, 2, 0, NULL, NULL);
  if (result == OK) (*s->player)->Destroy(s->player);
  else if (s->player) return 1000;
  s->player = NULL;
  return result;
}

int refused_parameters(void) {
  struct Sound s;
  Object o;
  R n, state;
  Id id;
  const R options[] = {7, 1}, yes[] = {1, 1}, no[] = {0, 0};
  CHECK(slCreateEngine(NULL, 0, NULL, 0, NULL, NULL) == PARAMETER);
  CHECK(slCreateEngine(&o, 1, NULL, 0, NULL, NULL) == PARAMETER && !o);
  CHECK(slCreateEngine(&o, 1, options, 0, NULL, NULL) == PARAMETER);
  CHECK(slCreateEngine(&o, 0, NULL, 1, NULL, NULL) == PARAMETER);
  const Id record[] = {SL_IID_RECORD};
  CHECK(slCreateEngine(&o, 0, NULL, 1, record, yes) == UNSUPPORTED);
  CHECK(slQueryNumSupportedEngineInterfaces(NULL) == PARAMETER);
  CHECK(slQueryNumSupportedEngineInterfaces(&n) == OK && n == 6);
  CHECK(slQuerySupportedEngineInterfaces(0, &id) == OK && ((const R*)id)[0] == ((const R*)SL_IID_OBJECT)[0]);
  CHECK(slQuerySupportedEngineInterfaces(n, &id) == PARAMETER && !id);

  // Nothing but SLObjectItf before Realize; one engine for the process.
  CHECK(slCreateEngine(&o, 0, NULL, 0, NULL, NULL) == OK);
  CHECK((*o)->GetInterface(o, SL_IID_ENGINE, &s.e) == PRECONDITIONS && !s.e);
  CHECK((*o)->GetInterface(o, NULL, &s.e) == PARAMETER);
  CHECK((*o)->GetInterface(o, SL_IID_ENGINE, NULL) == PARAMETER);
  CHECK((*o)->GetInterface(o, SL_IID_PLAY, &s.e) == UNSUPPORTED);
  CHECK((*o)->GetState(o, &state) == OK && state == 1);
  CHECK((*o)->Resume(o, 0) == PRECONDITIONS);
  CHECK((*o)->SetPriority(o, 0, 0) == UNSUPPORTED);
  CHECK(open_engine(&s) == 0);
  CHECK(s.engine == o && (*o)->Realize(o, 0) == OK);  // shared
  (*o)->Destroy(o);
  CHECK((*s.engine)->Realize(s.engine, 0) == PRECONDITIONS);
  CHECK((*s.engine)->GetState(s.engine, &state) == OK && state == 2);
  EffectCapabilities capabilities;
  CHECK((*s.engine)->GetInterface(s.engine, SL_IID_ANDROIDEFFECTCAPABILITIES, &capabilities) == UNSUPPORTED);

  char name[32];
  int16_t length = 5;
  CHECK((*s.e)->QuerySupportedExtension(s.e, 0, name, &length) == INSUFFICIENT && length == 21 && !strcmp(name, "ANDR"));
  CHECK((*s.e)->QuerySupportedExtension(s.e, 0, name, &length) == OK && !strcmp(name, "ANDROID_SDK_LEVEL_37"));
  CHECK((*s.e)->IsExtensionSupported(s.e, name, &n) == OK && n == 1);
  CHECK((*s.e)->QueryNumSupportedInterfaces(s.e, 0x1004, &n) == OK && n == 20);
  CHECK((*s.e)->QueryNumSupportedInterfaces(s.e, 0x1002, &n) == UNSUPPORTED);
  CHECK((*s.e)->CreateListener(s.e, &o, 0, NULL, NULL) == UNSUPPORTED);
  CHECK((*s.e)->CreateMidiPlayer(s.e, &o, NULL, NULL, NULL, NULL, NULL, 0, NULL, NULL) == UNSUPPORTED);
  CHECK((*s.e)->CreateExtensionObject(s.e, &o, NULL, 0, 0, NULL, NULL) == UNSUPPORTED && !o);
  CHECK((*s.e)->CreateAudioRecorder(s.e, NULL, NULL, NULL, 0, NULL, NULL) == PARAMETER);
  CHECK((*s.e)->CreateAudioRecorder(s.e, &o, NULL, NULL, 0, NULL, NULL) == PARAMETER && !o);

  // Formats.
  CHECK(refused(&s, 0, 48000000, 16, 16, 0, 2, -1) == PARAMETER);
  CHECK(refused(&s, 9, 48000000, 16, 16, 0, 2, -1) == CONTENT);
  CHECK(refused(&s, 1, 0, 16, 16, 0, 2, -1) == PARAMETER);
  CHECK(refused(&s, 1, 48000, 16, 16, 0, 2, -1) == CONTENT);  // in Hz: they are milliHertz
  CHECK(refused(&s, 1, 48000000, 16, 20, 0, 2, -1) == PARAMETER);
  CHECK(refused(&s, 1, 48000000, 24, 16, 0, 2, -1) == PARAMETER);
  CHECK(refused(&s, 1, 48000000, 24, 32, 0, 2, -1) == CONTENT);
  CHECK(refused(&s, 1, 48000000, 16, 16, 3, 2, -1) == PARAMETER);
  CHECK(refused(&s, 2, 48000000, 16, 16, 0x30, 2, -1) == CONTENT);
  CHECK(refused(&s, 1, 48000000, 16, 16, 0, 3, -1) == PARAMETER);
  CHECK(refused(&s, 1, 48000000, 16, 16, 0, 1, -1) == CONTENT);
  CHECK(refused(&s, 1, 48000000, 16, 16, 0, 2, 3) == PARAMETER);
  CHECK(refused(&s, 1, 48000000, 8, 8, 0, 2, 1) == PARAMETER);
  CHECK(refused(&s, 1, 48000000, 32, 32, 0, 2, 4) == PARAMETER);
  CHECK(refused(&s, 6, 48000000, 32, 32, 0, 2, 3) == OK);

  // Sources, sinks and interfaces.
  struct Pcm p = pcm16(1, 48000);
  struct Queue from = {SIMPLE_QUEUE, 0}, unknown = {99, 1};
  struct Mix to = {4, NULL}, uri = {1, NULL};
  struct Data source = {&from, &p}, sink = {&to, NULL};
  CHECK((*s.e)->CreateAudioPlayer(s.e, NULL, &source, &sink, 0, NULL, NULL) == PARAMETER);
  CHECK((*s.e)->CreateAudioPlayer(s.e, &o, NULL, &sink, 0, NULL, NULL) == PARAMETER);
  CHECK((*s.e)->CreateAudioPlayer(s.e, &o, &source, &sink, 0, NULL, NULL) == PARAMETER);  // no buffer
  from.buffers = 2;
  CHECK((*s.e)->CreateAudioPlayer(s.e, &o, &source, NULL, 0, NULL, NULL) == PARAMETER);
  CHECK((*s.e)->CreateAudioPlayer(s.e, &o, &source, &sink, 0, NULL, NULL) == PARAMETER);  // no mix
  to.mix = s.engine;
  CHECK((*s.e)->CreateAudioPlayer(s.e, &o, &source, &sink, 0, NULL, NULL) == PARAMETER);
  Object unrealized;
  CHECK((*s.e)->CreateOutputMix(s.e, &unrealized, 0, NULL, NULL) == OK);
  to.mix = unrealized;
  CHECK((*s.e)->CreateAudioPlayer(s.e, &o, &source, &sink, 0, NULL, NULL) == PRECONDITIONS);
  (*unrealized)->Destroy(unrealized);
  to.mix = s.mix;
  source.format = NULL;
  CHECK((*s.e)->CreateAudioPlayer(s.e, &o, &source, &sink, 0, NULL, NULL) == CONTENT);
  source.format = &p;
  source.locator = &unknown;
  CHECK((*s.e)->CreateAudioPlayer(s.e, &o, &source, &sink, 0, NULL, NULL) == PARAMETER);
  source.locator = NULL;
  CHECK((*s.e)->CreateAudioPlayer(s.e, &o, &source, &sink, 0, NULL, NULL) == CONTENT);
  struct { R type; const char* mime; R container; } mime = {1, NULL, 1};
  source.locator = &uri;
  source.format = &mime;
  CHECK((*s.e)->CreateAudioPlayer(s.e, &o, &source, &sink, 0, NULL, NULL) == PARAMETER);
  uri.mix = (Object) "file:///a.mp3";
  CHECK((*s.e)->CreateAudioPlayer(s.e, &o, &source, &sink, 0, NULL, NULL) == UNSUPPORTED && !o);
  const Id seek[] = {SL_IID_SEEK}, solo[] = {SL_IID_MUTESOLO}, null_id[] = {NULL};
  CHECK(create(&s, &p, 2, 1, seek, yes) == UNSUPPORTED);
  CHECK(create(&s, &p, 2, 1, solo, yes) == UNSUPPORTED);
  CHECK(create(&s, &p, 2, 1, record, yes) == UNSUPPORTED);
  CHECK(create(&s, &p, 2, 1, null_id, no) == PARAMETER);
  // An unavailable interface that is not required is ignored; one not asked for is refused.
  CHECK(create(&s, &p, 2, 1, record, no) == OK);
  Volume volume;
  CHECK((*s.player)->GetInterface(s.player, SL_IID_VOLUME, &volume) == PRECONDITIONS);
  CHECK((*s.player)->Realize(s.player, 0) == OK);
  CHECK((*s.player)->Realize(s.player, 0) == PRECONDITIONS);
  CHECK((*s.player)->GetInterface(s.player, SL_IID_VOLUME, &volume) == UNSUPPORTED && !volume);
  CHECK((*s.player)->GetInterface(s.player, SL_IID_ANDROIDSIMPLEBUFFERQUEUE, &volume) == UNSUPPORTED);
  // The mix stays while a player is on it.
  (*s.mix)->Destroy(s.mix);
  CHECK((*s.mix)->GetState(s.mix, &state) == OK && state == 2);
  (*s.player)->Destroy(s.player);
  s.player = NULL;

  // 32 objects, the engine and the mix among them.
  Object many[31];
  for (int i = 0; i < 30; i++) CHECK((*s.e)->CreateOutputMix(s.e, &many[i], 0, NULL, NULL) == OK);
  CHECK((*s.e)->CreateOutputMix(s.e, &many[30], 0, NULL, NULL) == MEMORY && !many[30]);
  CHECK(create(&s, &p, 2, 0, NULL, NULL) == MEMORY);
  for (int i = 0; i < 30; i++) (*many[i])->Destroy(many[i]);

  OutputMix mix;
  int32_t devices = 0;
  R device = 0;
  CHECK((*s.mix)->GetInterface(s.mix, SL_IID_OUTPUTMIX, &mix) == OK);
  CHECK((*mix)->GetDestinationOutputDeviceIDs(mix, &devices, &device) == INSUFFICIENT && devices == 1);
  CHECK((*mix)->GetDestinationOutputDeviceIDs(mix, &devices, &device) == OK && device == 0xFFFFFFFE);
  CHECK((*mix)->ReRoute(mix, 1, &device) == OK && (*mix)->ReRoute(mix, 2, &device) == PARAMETER);
  close_all(&s);
  return 0;
}

// --- The interfaces' values, asynchronous Realize ------------------------------------------------------

struct Async { int events, result, state; };
static void realized(Object o, const void* context, R event, R result, R param, void* itf) {
  struct Async* a = (struct Async*)context;
  a->result = result;
  a->state = param;
  SET(a->events, event == 2 && !itf ? 1 : -1);
}
static void added(Dynamic d, void* context, R event, R result, Id id) {
  struct Async* a = context;
  a->result = result;
  a->state = ((const R*)id)[0] == ((const R*)SL_IID_PLAYBACKRATE)[0];
  SET(a->events, event == 2 ? 1 : -1);
}

int interface_values(void) {
  struct Sound s;
  struct Pcm p = pcm16(2, 48000);
  const Id ids[] = {SL_IID_BUFFERQUEUE, SL_IID_VOLUME, SL_IID_MUTESOLO, SL_IID_EFFECTSEND, SL_IID_PREFETCHSTATUS,
                    SL_IID_ANDROIDCONFIGURATION, SL_IID_EQUALIZER};
  const R yes[] = {1, 1, 1, 1, 1, 1, 0};
  CHECK(open_engine(&s) == 0);
  CHECK(create(&s, &p, 2, 7, ids, yes) == OK);
  Object o = s.player;

  // Before Realize: the configuration.
  Configuration c;
  R v = 1, size = 4;
  CHECK((*o)->GetInterface(o, SL_IID_ANDROIDCONFIGURATION, &c) == OK);
  CHECK((*c)->SetConfiguration(c, "androidPlaybackStreamType", &v, 4) == OK);
  v = 77;
  CHECK((*c)->GetConfiguration(c, "androidPlaybackStreamType", &size, &v) == OK && v == 1 && size == 4);
  CHECK((*c)->GetConfiguration(c, "androidPerformanceMode", &size, &v) == OK && v == 1);
  size = 2;
  CHECK((*c)->GetConfiguration(c, "androidPerformanceMode", &size, &v) == INSUFFICIENT && size == 4);
  CHECK((*c)->SetConfiguration(c, "androidPerformanceMode", &v, 2) == INSUFFICIENT);
  CHECK((*c)->SetConfiguration(c, "autre", &v, 4) == PARAMETER);
  CHECK((*c)->SetConfiguration(c, NULL, &v, 4) == PARAMETER);
  v = 12;
  CHECK((*c)->SetConfiguration(c, "androidPlaybackStreamType", &v, 4) == PARAMETER);

  struct Async async = {0};
  CHECK((*o)->RegisterCallback(o, realized, &async) == OK);
  CHECK((*o)->Realize(o, 1) == OK);
  WAIT(GET(async.events) == 1);
  CHECK(async.result == OK && async.state == 2);
  v = 1;
  CHECK((*c)->SetConfiguration(c, "androidPlaybackStreamType", &v, 4) == PRECONDITIONS);
  size = 4;  // an effect send, even on a fast track: no low latency
  CHECK((*c)->GetConfiguration(c, "androidPerformanceMode", &size, &v) == OK && v == 0);

  Id equalizer;
  CHECK((*o)->GetInterface(o, SL_IID_EQUALIZER, &equalizer) == UNSUPPORTED);
  Volume volume;
  int16_t level;
  CHECK((*o)->GetInterface(o, SL_IID_VOLUME, &volume) == OK);
  CHECK((*volume)->GetMaxVolumeLevel(volume, &level) == OK && level == 0);
  CHECK((*volume)->SetVolumeLevel(volume, 1) == PARAMETER && (*volume)->SetVolumeLevel(volume, -1200) == OK);
  CHECK((*volume)->GetVolumeLevel(volume, &level) == OK && level == -1200);
  CHECK((*volume)->SetStereoPosition(volume, -1001) == PARAMETER && (*volume)->SetStereoPosition(volume, -300) == OK);
  CHECK((*volume)->GetStereoPosition(volume, &level) == OK && level == -300);
  CHECK((*volume)->SetMute(volume, 7) == OK && (*volume)->GetMute(volume, &v) == OK && v == 1);

  MuteSolo solo;
  uint8_t channels;
  CHECK((*o)->GetInterface(o, SL_IID_MUTESOLO, &solo) == OK);
  CHECK((*solo)->GetNumChannels(solo, &channels) == OK && channels == 2);
  CHECK((*solo)->SetChannelSolo(solo, 2, 1) == PARAMETER && (*solo)->SetChannelSolo(solo, 1, 1) == OK);
  CHECK((*solo)->GetChannelSolo(solo, 1, &v) == OK && v == 1 && (*solo)->GetChannelMute(solo, 1, &v) == OK && v == 0);

  EffectSend send;
  CHECK((*o)->GetInterface(o, SL_IID_EFFECTSEND, &send) == OK);
  CHECK((*send)->SetDirectLevel(send, 1) == PARAMETER && (*send)->SetDirectLevel(send, -600) == OK);
  CHECK((*send)->GetDirectLevel(send, &level) == OK && level == -600);
  CHECK((*send)->EnableEffectSend(send, &v, 1, 0) == PARAMETER);

  Prefetch prefetch;
  CHECK((*o)->GetInterface(o, SL_IID_PREFETCHSTATUS, &prefetch) == OK);
  CHECK((*prefetch)->GetPrefetchStatus(prefetch, &v) == OK && v == 1);

  // Added later: the rate.
  Dynamic dynamic;
  PlaybackRate rate;
  CHECK((*o)->GetInterface(o, SL_IID_DYNAMICINTERFACEMANAGEMENT, &dynamic) == OK);
  CHECK((*o)->GetInterface(o, SL_IID_PLAYBACKRATE, &rate) == UNSUPPORTED);
  CHECK((*dynamic)->AddInterface(dynamic, SL_IID_EQUALIZER, 0) == UNSUPPORTED);
  CHECK((*dynamic)->AddInterface(dynamic, SL_IID_VOLUME, 0) == PRECONDITIONS);
  async.events = 0;
  CHECK((*dynamic)->RegisterCallback(dynamic, added, &async) == OK);
  CHECK((*dynamic)->AddInterface(dynamic, SL_IID_PLAYBACKRATE, 1) == OK);
  WAIT(GET(async.events) == 1);
  CHECK(async.result == OK && async.state == 1);
  CHECK((*o)->GetInterface(o, SL_IID_PLAYBACKRATE, &rate) == OK);
  int16_t least, most, step;
  CHECK((*rate)->GetRateRange(rate, 0, &least, &most, &step, &v) == OK);
  CHECK(least == 500 && most == 2000 && step == 0 && v == 0x400);
  CHECK((*rate)->SetRate(rate, 499) == PARAMETER && (*rate)->SetRate(rate, 1500) == OK);
  CHECK((*rate)->SetPropertyConstraints(rate, 0x800) == UNSUPPORTED && (*rate)->SetPropertyConstraints(rate, 1) == PARAMETER);

  Play play;
  CHECK((*o)->GetInterface(o, SL_IID_PLAY, &play) == OK);
  CHECK((*play)->GetDuration(play, &v) == OK && v == 0xFFFFFFFF);
  CHECK((*play)->SetPlayState(play, 4) == PARAMETER && (*play)->SetCallbackEventsMask(play, 0x20) == PARAMETER);
  CHECK((*play)->GetMarkerPosition(play, &v) == PRECONDITIONS && v == 0xFFFFFFFF);
  CHECK((*play)->SetMarkerPosition(play, 0xFFFFFFFF) == PARAMETER && (*play)->SetMarkerPosition(play, 20) == OK);
  CHECK((*play)->GetMarkerPosition(play, &v) == OK && v == 20);
  CHECK((*play)->GetPositionUpdatePeriod(play, &v) == OK && v == 1000 && (*play)->SetPositionUpdatePeriod(play, 0) == PARAMETER);
  close_all(&s);
  return 0;
}

// --- States, positions, an empty queue ------------------------------------------------------------------

static int16_t second[48000];  // one second of 440 Hz, mono
static void fill_second(void) {
  struct Sine sine;
  sine_start(&sine, 48000, 0.5);
  for (int i = 0; i < 48000; i++) second[i] = (int16_t)(sine_next(&sine) * 32767);
}

struct Events { int markers, positions, ends, buffers; };
static void count_event(Play play, void* context, R event) {
  struct Events* e = context;
  if (event == AT_MARKER) SET(e->markers, e->markers + 1);
  if (event == AT_NEW_POSITION) SET(e->positions, e->positions + 1);
  if (event == AT_END) SET(e->ends, e->ends + 1);
}
static void count_buffer(BufferQueue queue, void* context) {
  struct Events* e = context;
  SET(e->buffers, e->buffers + 1);
}

int states_and_positions(void) {
  struct Sound s;
  struct Pcm p = pcm16(1, 48000);
  struct Events e = {0};
  struct QueueState q;
  R position, before;
  const Id ids[] = {SL_IID_ANDROIDSIMPLEBUFFERQUEUE};
  int failed = open_player(&s, &p, 2, 1, ids);
  if (failed) return failed;
  fill_second();
  CHECK((*s.queue)->RegisterCallback(s.queue, count_buffer, &e) == OK);
  CHECK((*s.play)->RegisterCallback(s.play, count_event, &e) == OK);
  CHECK((*s.play)->SetCallbackEventsMask(s.play, AT_END | AT_MARKER | AT_NEW_POSITION) == OK);
  CHECK((*s.play)->SetMarkerPosition(s.play, 50) == OK && (*s.play)->SetPositionUpdatePeriod(s.play, 20) == OK);
  CHECK((*s.queue)->Enqueue(s.queue, NULL, 2) == PARAMETER && (*s.queue)->Enqueue(s.queue, second, 0) == PARAMETER);

  // Playing an empty queue ends at once; the state stays PLAYING and Enqueue starts the sound.
  CHECK((*s.play)->SetPlayState(s.play, PLAYING) == OK);
  WAIT(GET(e.ends) == 1);
  usleep(30000);
  CHECK((*s.queue)->RegisterCallback(s.queue, NULL, NULL) == PRECONDITIONS);
  CHECK((*s.queue)->Enqueue(s.queue, second, 4800 * 2) == OK);  // 100 ms
  WAIT(GET(e.ends) == 2);
  WAIT(GET(e.markers) == 1 && GET(e.positions) == 5);
  CHECK(e.buffers == 1);
  CHECK((*s.queue)->GetState(s.queue, &q) == OK && q.count == 0 && q.index == 1);
  usleep(50000);  // the end of the track's buffer

  // A pause holds the position, then it goes on.
  CHECK((*s.queue)->Enqueue(s.queue, second, sizeof second) == OK);
  CHECK((*s.queue)->Enqueue(s.queue, second, sizeof second) == OK);
  CHECK((*s.queue)->Enqueue(s.queue, second, sizeof second) == INSUFFICIENT);
  WAIT((*s.play)->GetPosition(s.play, &position) == OK && position >= 60);
  CHECK((*s.play)->SetPlayState(s.play, PAUSED) == OK);
  CHECK((*s.play)->GetPosition(s.play, &before) == OK && before >= position && before < 1000);
  usleep(50000);
  CHECK((*s.play)->GetPosition(s.play, &position) == OK && position == before);
  CHECK((*s.play)->SetPlayState(s.play, PLAYING) == OK);
  WAIT((*s.play)->GetPosition(s.play, &position) == OK && position > before + 20);
  // Stopped: back to 0, the queue kept, then dropped.
  CHECK((*s.play)->SetPlayState(s.play, STOPPED) == OK);
  CHECK((*s.play)->GetPosition(s.play, &position) == OK && position == 0);
  CHECK((*s.queue)->GetState(s.queue, &q) == OK && q.count == 2 && q.index == 1);
  CHECK((*s.queue)->Clear(s.queue) == OK);
  CHECK((*s.queue)->GetState(s.queue, &q) == OK && q.count == 0 && q.index == 0);
  CHECK((*s.queue)->RegisterCallback(s.queue, NULL, NULL) == OK);
  close_all(&s);
  return 0;
}

// --- The volume: 50 ms of each setting, one after the other in the same track --------------------------------

int volumes(void) {
  struct Sound s;
  struct Pcm p = pcm16(2, 48000);
  struct Events e = {0};
  static int16_t constant[2400 * 2];
  Volume volume;
  MuteSolo solo;
  const Id ids[] = {SL_IID_ANDROIDSIMPLEBUFFERQUEUE, SL_IID_VOLUME, SL_IID_MUTESOLO};
  int failed = open_player(&s, &p, 1, 3, ids);
  if (failed) return failed;
  CHECK((*s.player)->GetInterface(s.player, SL_IID_VOLUME, &volume) == OK);
  CHECK((*s.player)->GetInterface(s.player, SL_IID_MUTESOLO, &solo) == OK);
  for (int i = 0; i < 4800; i++) constant[i] = 16384;
  CHECK((*s.play)->RegisterCallback(s.play, count_event, &e) == OK);
  CHECK((*s.play)->SetCallbackEventsMask(s.play, AT_END) == OK);
  for (int step = 0; step < 6; step++) {
    if (step == 1) CHECK((*volume)->SetVolumeLevel(volume, -2000) == OK);  // a tenth
    if (step == 2) CHECK((*volume)->SetVolumeLevel(volume, 0) == OK && (*volume)->EnableStereoPosition(volume, 1) == OK &&
                         (*volume)->SetStereoPosition(volume, 500) == OK);  // the left halved
    if (step == 3) CHECK((*volume)->EnableStereoPosition(volume, 0) == OK && (*solo)->SetChannelMute(solo, 0, 1) == OK);
    if (step == 4) CHECK((*solo)->SetChannelMute(solo, 0, 0) == OK && (*solo)->SetChannelSolo(solo, 0, 1) == OK);
    if (step == 5) CHECK((*volume)->SetMute(volume, 1) == OK);
    CHECK((*s.queue)->Enqueue(s.queue, constant, sizeof constant) == OK);
    if (step == 0) CHECK((*s.play)->SetPlayState(s.play, PLAYING) == OK);
    WAIT(GET(e.ends) == step + 1);
    usleep(100000);  // played to its last frame
  }
  close_all(&s);
  return 0;
}

// --- Calls from the callbacks, two players at once ----------------------------------------------------------

struct Self { struct Sound* s; int calls, done; R results[4]; };
static void stop_itself(BufferQueue queue, void* context) {
  struct Self* self = context;
  self->results[0] = (*self->s->play)->SetPlayState(self->s->play, STOPPED);
  self->results[1] = (*queue)->Clear(queue);
  self->results[2] = (*queue)->Enqueue(queue, second, 960);
  SET(self->calls, self->calls + 1);
}
static void destroy_itself(BufferQueue queue, void* context) {
  struct Self* self = context;
  Object player = self->s->player;
  self->s->player = NULL;
  (*player)->Destroy(player);
  SET(self->done, 1);
}
static void destroy_at_end(Play play, void* context, R event) {
  if (event == AT_END) destroy_itself(NULL, context);
}
static void again(BufferQueue queue, void* context) {
  struct Self* self = context;
  (*queue)->Enqueue(queue, second, 960);
  SET(self->calls, self->calls + 1);
}

int calls_from_callbacks(void) {
  struct Sound s;
  struct Pcm p = pcm16(1, 48000);
  const Id ids[] = {SL_IID_ANDROIDSIMPLEBUFFERQUEUE};
  fill_second();
  for (int way = 0; way < 3; way++) {
    int failed = open_player(&s, &p, 4, 1, ids);
    if (failed) return failed;
    struct Self self = {&s};
    if (way < 2) CHECK((*s.queue)->RegisterCallback(s.queue, way ? destroy_itself : stop_itself, &self) == OK);
    if (way == 2) CHECK((*s.play)->RegisterCallback(s.play, destroy_at_end, &self) == OK &&
                        (*s.play)->SetCallbackEventsMask(s.play, AT_END) == OK);
    CHECK((*s.queue)->Enqueue(s.queue, second, 960) == OK);
    if (way < 2) CHECK((*s.queue)->Enqueue(s.queue, second, 9600) == OK);
    CHECK((*s.play)->SetPlayState(s.play, PLAYING) == OK);
    if (way == 0) {
      WAIT(GET(self.calls) == 1);
      usleep(50000);
      struct QueueState q;
      CHECK(self.calls == 1 && self.results[0] == OK && self.results[1] == OK && self.results[2] == OK);
      CHECK((*s.queue)->GetState(s.queue, &q) == OK && q.count <= 1);
    } else {
      WAIT(GET(self.done));
      usleep(20000);
    }
    close_all(&s);
  }
  return 0;
}

// `count` players opened, played and destroyed while another plays; each destroyed while its callback runs.
int open_and_close(int count) {
  struct Sound other, s;
  struct Pcm p = pcm16(1, 48000);
  const Id ids[] = {SL_IID_ANDROIDSIMPLEBUFFERQUEUE};
  fill_second();
  int failed = open_player(&other, &p, 2, 1, ids);
  if (failed) return failed;
  struct Self background = {&other}, self;
  CHECK((*other.queue)->RegisterCallback(other.queue, again, &background) == OK);
  CHECK((*other.queue)->Enqueue(other.queue, second, 960) == OK && (*other.queue)->Enqueue(other.queue, second, 960) == OK);
  CHECK((*other.play)->SetPlayState(other.play, PLAYING) == OK);
  for (int i = 0; i < count; i++) {
    failed = open_player(&s, &p, 2, 1, ids);
    if (failed) return failed;
    memset(&self, 0, sizeof self);
    CHECK((*s.queue)->RegisterCallback(s.queue, again, &self) == OK);
    CHECK((*s.queue)->Enqueue(s.queue, second, 960) == OK && (*s.queue)->Enqueue(s.queue, second, 960) == OK);
    CHECK((*s.play)->SetPlayState(s.play, PLAYING) == OK);
    usleep(i % 5 * 1000);
    (*s.player)->Destroy(s.player);
    const int calls = GET(self.calls);
    if (i % 20 == 0) {
      usleep(20000);
      CHECK(GET(self.calls) == calls);  // none after Destroy
    }
    (*s.mix)->Destroy(s.mix);
    (*s.engine)->Destroy(s.engine);
  }
  const int calls = GET(background.calls);
  WAIT(GET(background.calls) > calls + 2);
  close_all(&other);
  return 0;
}

// --- Recording ------------------------------------------------------------------------------------------

// What the last recorder gave, for the test to look at: its first channel, of full scale 1.
float recorded[4 * 48000];
int recorded_frames;

struct Device { R type, device_type, device_id; const void* device; };
struct Recording {
  Object engine, recorder;
  Engine e;
  Record record;
  BufferQueue queue;
  Configuration config;
};
static int open_recording_engine(struct Recording* r) {
  memset(r, 0, sizeof *r);
  CHECK(slCreateEngine(&r->engine, 0, NULL, 0, NULL, NULL) == OK);
  CHECK((*r->engine)->Realize(r->engine, 0) == OK);
  CHECK((*r->engine)->GetInterface(r->engine, SL_IID_ENGINE, &r->e) == OK);
  return 0;
}
static R create_recorder(struct Recording* r, struct Pcm* pcm, R buffers, R count, const Id* ids, const R* required) {
  struct Device from = {3, 1, 0xFFFFFFFF, NULL};
  struct Queue to = {SIMPLE_QUEUE, buffers};
  struct Data source = {&from, NULL}, sink = {&to, pcm};
  return (*r->e)->CreateAudioRecorder(r->e, &r->recorder, &source, &sink, count, ids, required);
}
static int open_recorder(struct Recording* r, struct Pcm* pcm, R buffers) {
  const Id ids[] = {SL_IID_ANDROIDSIMPLEBUFFERQUEUE, SL_IID_ANDROIDCONFIGURATION};
  const R yes[] = {1, 1};
  int failed = open_recording_engine(r);
  if (failed) return failed;
  CHECK(create_recorder(r, pcm, buffers, 2, ids, yes) == OK);
  CHECK((*r->recorder)->GetInterface(r->recorder, SL_IID_ANDROIDCONFIGURATION, &r->config) == OK);
  CHECK((*r->recorder)->GetInterface(r->recorder, SL_IID_RECORD, &r->record) == PRECONDITIONS);
  CHECK((*r->recorder)->Realize(r->recorder, 0) == OK);
  CHECK((*r->recorder)->GetInterface(r->recorder, SL_IID_RECORD, &r->record) == OK);
  CHECK((*r->recorder)->GetInterface(r->recorder, SL_IID_ANDROIDSIMPLEBUFFERQUEUE, &r->queue) == OK);
  return 0;
}
static void close_recording(struct Recording* r) {
  if (r->recorder) (*r->recorder)->Destroy(r->recorder);
  (*r->engine)->Destroy(r->engine);
}

struct Takes {
  struct Pcm pcm;
  uint8_t buffers[4][480 * 8 * 4];
  int next, filled, wanted, other_thread, different, refused;  // filled: buffers
  long thread;
};
static float sample_at(const uint8_t* p, const struct Pcm* pcm) {
  union { float f; int32_t i; uint32_t u; } v = {0};
  const int bytes = pcm->container / 8;
  for (int b = 0; b < bytes; b++) v.u |= (R)p[b] << (8 * (4 - bytes + b));
  if (pcm->representation == 3) return v.f;
  return (float)((bytes == 1 ? (int32_t)(v.u ^ 0x80000000u) : v.i) / 2147483648.);
}
static void take_buffer(BufferQueue queue, void* context) {
  struct Takes* t = context;
  if (pthread_self() != t->thread) t->other_thread = 1;
  if (t->filled == t->wanted) return;
  const int bytes = t->pcm.container / 8, channels = t->pcm.channels;
  uint8_t* buffer = t->buffers[t->filled % 4];
  for (int i = 0; i < 480 * channels; i++) {
    const float x = sample_at(buffer + i * bytes, &t->pcm);
    if (i % channels == 0 && recorded_frames < (int)(sizeof recorded / sizeof *recorded)) recorded[recorded_frames++] = x;
    // The microphone has one channel: two have it both, and of more, which have no place, only the first.
    else if (x != (channels == 2 ? recorded[recorded_frames - 1] : 0)) t->different = 1;
  }
  if ((*queue)->Enqueue(queue, buffer, 480 * channels * bytes) != OK) t->refused = 1;
  SET(t->filled, t->filled + 1);
}

static struct Takes takes;
// `buffers` buffers of 480 frames, given again as soon as they are full.
int record_to_queue(int rate, int channels, int container, int representation, int buffers) {
  struct Recording r;
  struct Takes* t = &takes;
  memset(t, 0, sizeof *t);
  recorded_frames = 0;
  t->pcm = pcm16(channels, rate);
  t->pcm.bits = t->pcm.container = container;
  t->pcm.representation = representation;
  if (representation) t->pcm.type = PCM_EX;
  t->wanted = buffers;
  t->thread = pthread_self();
  int failed = open_recorder(&r, &t->pcm, 4);
  if (failed) return failed;
  CHECK((*r.queue)->RegisterCallback(r.queue, take_buffer, t) == OK);
  const R size = 480 * channels * container / 8;
  for (int i = 0; i < 4; i++) CHECK((*r.queue)->Enqueue(r.queue, t->buffers[i], size) == OK);
  CHECK((*r.queue)->Enqueue(r.queue, t->buffers[0], size) == INSUFFICIENT);
  R state, position;
  CHECK((*r.record)->GetRecordState(r.record, &state) == OK && state == STOPPED);
  CHECK((*r.record)->SetRecordState(r.record, 3) == OK);
  CHECK((*r.record)->GetRecordState(r.record, &state) == OK && state == 3);
  CHECK((*r.queue)->RegisterCallback(r.queue, NULL, NULL) == PRECONDITIONS);
  WAIT(GET(t->filled) == buffers);
  CHECK((*r.record)->GetPosition(r.record, &position) == OK && position >= (R)(480000ll * buffers / rate));
  CHECK((*r.record)->SetRecordState(r.record, STOPPED) == OK);
  usleep(30000);  // a call that had begun
  struct QueueState q, later;
  CHECK((*r.queue)->GetState(r.queue, &q) == OK && q.index >= (R)buffers && q.count + q.index == 4u + buffers);
  usleep(50000);
  CHECK((*r.queue)->GetState(r.queue, &later) == OK && later.index == q.index);
  CHECK((*r.queue)->Clear(r.queue) == OK && (*r.queue)->GetState(r.queue, &q) == OK && q.count == 0 && q.index == 0);
  CHECK(t->other_thread == 1 && !t->different && !t->refused);
  close_recording(&r);
  return 0;
}

struct RecordEvents { int markers, positions, stalls, others; R first_marker; };
static void count_record_event(Record record, void* context, R event) {
  struct RecordEvents* e = context;
  if (event == AT_MARKER) (*record)->GetPosition(record, &e->first_marker);
  int* n = event == AT_MARKER ? &e->markers : event == AT_NEW_POSITION ? &e->positions : event == 0x10 ? &e->stalls : &e->others;
  SET(*n, *n + 1);
}

struct Giver { int16_t buffer[480]; int giving; };
static void give_while(BufferQueue queue, void* context) {
  struct Giver* g = context;
  if (GET(g->giving)) (*queue)->Enqueue(queue, g->buffer, sizeof g->buffer);
}

int record_events(void) {
  static struct Giver giver;
  struct Recording r;
  struct Pcm p = pcm16(1, 48000);
  struct RecordEvents e = {0};
  R v, position;
  int failed = open_recorder(&r, &p, 1);
  if (failed) return failed;
  CHECK((*r.record)->GetPosition(r.record, &v) == OK && v == 0 && (*r.record)->GetPosition(r.record, NULL) == PARAMETER);
  CHECK((*r.record)->SetRecordState(r.record, 0) == PARAMETER && (*r.record)->SetRecordState(r.record, 4) == PARAMETER);
  CHECK((*r.record)->SetDurationLimit(r.record, 10) == OK);  // of no effect
  CHECK((*r.record)->SetCallbackEventsMask(r.record, 0x40) == PARAMETER);
  CHECK((*r.record)->GetMarkerPosition(r.record, &v) == PRECONDITIONS && (*r.record)->SetMarkerPosition(r.record, 0xFFFFFFFF) == PARAMETER);
  CHECK((*r.record)->GetPositionUpdatePeriod(r.record, &v) == OK && v == 1000 && (*r.record)->SetPositionUpdatePeriod(r.record, 0) == PARAMETER);

  CHECK((*r.record)->RegisterCallback(r.record, count_record_event, &e) == OK);
  CHECK((*r.record)->SetMarkerPosition(r.record, 100) == OK && (*r.record)->GetMarkerPosition(r.record, &v) == OK && v == 100);
  CHECK((*r.record)->SetPositionUpdatePeriod(r.record, 50) == OK);
  CHECK((*r.record)->SetCallbackEventsMask(r.record, AT_MARKER | AT_NEW_POSITION | 0x10) == OK);
  CHECK((*r.record)->GetCallbackEventsMask(r.record, &v) == OK && v == (AT_MARKER | AT_NEW_POSITION | 0x10));
  SET(giver.giving, 1);
  CHECK((*r.queue)->RegisterCallback(r.queue, give_while, &giver) == OK);
  give_while(r.queue, &giver);
  CHECK((*r.record)->SetRecordState(r.record, 3) == OK);
  WAIT(GET(e.positions) >= 4);
  CHECK((*r.record)->GetPosition(r.record, &position) == OK && position >= 200);
  CHECK(GET(e.markers) == 1 && e.first_marker >= 100 && GET(e.stalls) == 0);
  SET(giver.giving, 0);  // nobody gives a buffer: the recording has no more room
  WAIT(GET(e.stalls) >= 1);
  CHECK((*r.record)->SetRecordState(r.record, PAUSED) == OK && (*r.record)->GetRecordState(r.record, &v) == OK && v == PAUSED);
  usleep(30000);

  // Without the mask, none of them; a new recording counts from 0.
  CHECK((*r.record)->SetCallbackEventsMask(r.record, 0) == OK && (*r.record)->ClearMarkerPosition(r.record) == OK);
  CHECK((*r.record)->GetMarkerPosition(r.record, &v) == PRECONDITIONS);
  const struct RecordEvents before = e;
  SET(giver.giving, 1);
  give_while(r.queue, &giver);
  CHECK((*r.record)->SetRecordState(r.record, 3) == OK);
  CHECK((*r.record)->GetPosition(r.record, &position) == OK && position < 200);
  WAIT((*r.record)->GetPosition(r.record, &position) == OK && position >= 300);
  CHECK(e.markers == before.markers && e.positions == before.positions && e.stalls == before.stalls && e.others == 0);
  close_recording(&r);  // while it records
  return 0;
}

static R recorder_refused(struct Recording* r, R channels, R rate, R bits, R container, R mask, R endianness, int representation) {
  struct Pcm p = {representation < 0 ? PCM : PCM_EX, channels, rate, bits, container, mask, endianness, (R)representation};
  const R result = create_recorder(r, &p, 2, 0, NULL, NULL);
  if (result == OK) (*r->recorder)->Destroy(r->recorder);
  else if (r->recorder) return 1000;
  r->recorder = NULL;
  return result;
}
#define RECORDER() (*r.e)->CreateAudioRecorder(r.e, &r.recorder, &source, &sink, 0, NULL, NULL)

int record_refused(void) {
  struct Recording r;
  R n;
  Id id;
  int failed = open_recording_engine(&r);
  if (failed) return failed;
  CHECK((*r.e)->QueryNumSupportedInterfaces(r.e, 0x1005, &n) == OK && n == 9);
  CHECK((*r.e)->QuerySupportedInterfaces(r.e, 0x1005, 2, &id) == OK && ((const R*)id)[0] == ((const R*)SL_IID_RECORD)[0]);
  // The format of the sink.
  CHECK(recorder_refused(&r, 0, 48000000, 16, 16, 0, 2, -1) == PARAMETER);
  CHECK(recorder_refused(&r, 1, 48000, 16, 16, 0, 2, -1) == CONTENT);
  CHECK(recorder_refused(&r, 1, 48000000, 24, 32, 0, 2, -1) == CONTENT);
  CHECK(recorder_refused(&r, 1, 48000000, 16, 16, 0, 1, -1) == CONTENT);
  CHECK(recorder_refused(&r, 1, 48000000, 16, 16, 3, 2, -1) == PARAMETER);
  CHECK(recorder_refused(&r, 2, 48000000, 32, 32, 0x3, 2, 3) == OK);
  // The places.
  struct Pcm p = pcm16(1, 48000);
  struct Device from = {3, 1, 0xFFFFFFFF, NULL};
  struct Queue to = {SIMPLE_QUEUE, 2}, plain = {6, 2};
  struct Mix uri = {1, (Object) "file:///a.wav"};
  struct { R type; const char* mime; R container; } mime = {1, "audio/x-wav", 6};
  struct Data source = {&from, NULL}, sink = {&to, &p};
  CHECK((*r.e)->CreateAudioRecorder(r.e, NULL, &source, &sink, 0, NULL, NULL) == PARAMETER);
  CHECK((*r.e)->CreateAudioRecorder(r.e, &r.recorder, NULL, &sink, 0, NULL, NULL) == PARAMETER);
  CHECK((*r.e)->CreateAudioRecorder(r.e, &r.recorder, &source, NULL, 0, NULL, NULL) == PARAMETER);
  from.device = &from;
  CHECK(RECORDER() == PARAMETER);
  from.device = NULL;
  from.device_id = 7;
  CHECK(RECORDER() == PARAMETER);
  from.device_id = 0xFFFFFFFF;
  from.device_type = 9;
  CHECK(RECORDER() == PARAMETER);
  from.device_type = 2;  // a LED array
  from.device_id = 0xFFFFFFFD;
  CHECK(RECORDER() == PARAMETER);
  source.locator = &to;
  CHECK(RECORDER() == CONTENT);
  source.locator = NULL;
  CHECK(RECORDER() == CONTENT);
  from = (struct Device){3, 1, 0xFFFFFFFF, NULL};
  source.locator = &from;
  to.buffers = 0;
  CHECK(RECORDER() == PARAMETER);
  to.buffers = 2;
  sink.format = NULL;
  CHECK(RECORDER() == CONTENT);
  sink = (struct Data){&plain, &p};
  CHECK(RECORDER() == CONTENT);
  sink = (struct Data){&uri, &mime};  // to a file: wilhelm has none on Android
  CHECK(RECORDER() == PARAMETER && !r.recorder);
  // The interfaces: no effect on this device; the queue only when it is asked for.
  const Id play[] = {SL_IID_PLAY}, volume[] = {SL_IID_VOLUME}, echo[] = {SL_IID_ANDROIDACOUSTICECHOCANCELLATION};
  const R yes[] = {1}, no[] = {0};
  CHECK(create_recorder(&r, &p, 2, 1, play, yes) == UNSUPPORTED && create_recorder(&r, &p, 2, 1, volume, yes) == UNSUPPORTED);
  CHECK(create_recorder(&r, &p, 2, 1, echo, no) == OK && (*r.recorder)->Realize(r.recorder, 0) == OK);
  CHECK((*r.recorder)->GetInterface(r.recorder, SL_IID_ANDROIDSIMPLEBUFFERQUEUE, &id) == UNSUPPORTED && !id);
  CHECK((*r.recorder)->GetInterface(r.recorder, SL_IID_ANDROIDACOUSTICECHOCANCELLATION, &id) == UNSUPPORTED && !id);
  close_recording(&r);
  return 0;
}

// The configuration `preset` (0: none asked) and the encoder's settings, which are only kept.
int record_configuration(int preset, int wanted) {
  struct Recording r;
  struct Pcm p = pcm16(1, 16000);
  const Id ids[] = {SL_IID_ANDROIDCONFIGURATION, SL_IID_AUDIOENCODER, SL_IID_ANDROIDSIMPLEBUFFERQUEUE};
  const R yes[] = {1, 1, 1};
  R v = preset, size = 4;
  int failed = open_recording_engine(&r);
  if (failed) return failed;
  CHECK(create_recorder(&r, &p, 1, 3, ids, yes) == OK);
  CHECK((*r.recorder)->GetInterface(r.recorder, SL_IID_ANDROIDCONFIGURATION, &r.config) == OK);
  Configuration c = r.config;
  CHECK((*c)->GetConfiguration(c, "androidRecordingPreset", &size, &v) == OK && v == 1 && size == 4);
  v = preset;
  if (preset) CHECK((*c)->SetConfiguration(c, "androidRecordingPreset", &v, 4) == (R)wanted);
  CHECK((*c)->GetConfiguration(c, "androidRecordingPreset", &size, &v) == OK && v == (R)(preset && !wanted ? preset : 1));
  v = 0;  // NONE is not a preset
  if (!preset) CHECK((*c)->SetConfiguration(c, "androidRecordingPreset", &v, 4) == PARAMETER);
  CHECK((*c)->SetConfiguration(c, "androidRecordingPreset", &v, 3) == INSUFFICIENT);
  CHECK((*c)->SetConfiguration(c, "androidPlaybackStreamType", &v, 4) == PARAMETER);
  v = 4;
  CHECK((*c)->SetConfiguration(c, "androidPerformanceMode", &v, 4) == PARAMETER);
  size = 2;
  CHECK((*c)->GetConfiguration(c, "androidRecordingPreset", &size, &v) == INSUFFICIENT && size == 4);
  CHECK((*r.recorder)->Realize(r.recorder, 0) == OK);
  v = 1;
  CHECK((*c)->SetConfiguration(c, "androidRecordingPreset", &v, 4) == PRECONDITIONS);
  CHECK((*c)->GetConfiguration(c, "androidPerformanceMode", &size, &v) == OK && v == 0);

  Encoder encoder;
  struct EncoderSettings in = {{1, 2, 3, 4, 5, 6, 7, 8, 9, 10, 11, 12}}, out = {{0}};
  CHECK((*r.recorder)->GetInterface(r.recorder, SL_IID_AUDIOENCODER, &encoder) == OK);
  CHECK((*encoder)->GetEncoderSettings(encoder, &out) == OK && out.values[0] == 0 && out.values[11] == 0);
  CHECK((*encoder)->SetEncoderSettings(encoder, NULL) == PARAMETER && (*encoder)->SetEncoderSettings(encoder, &in) == OK);
  CHECK((*encoder)->GetEncoderSettings(encoder, &out) == OK && out.values[0] == 1 && out.values[11] == 12);
  close_recording(&r);
  return 0;
}

// The system does not give the input: Realize says so, the object stays unrealized.
int record_not_given(void) {
  struct Recording r;
  struct Pcm p = pcm16(1, 48000);
  R state;
  int failed = open_recording_engine(&r);
  if (failed) return failed;
  CHECK(create_recorder(&r, &p, 1, 0, NULL, NULL) == OK);
  CHECK((*r.recorder)->Realize(r.recorder, 0) == CONTENT);
  CHECK((*r.recorder)->GetState(r.recorder, &state) == OK && state == 1);
  close_recording(&r);
  return 0;
}

static void give_again(BufferQueue queue, void* context) {
  static int16_t buffer[480];
  (*queue)->Enqueue(queue, buffer, sizeof buffer);
  SET(*(int*)context, *(int*)context + 1);
}
// `count` recorders opened, started and destroyed while they record.
int record_open_and_close(int count) {
  static int calls;
  struct Pcm p = pcm16(1, 48000);
  for (int i = 0; i < count; i++) {
    struct Recording r;
    int failed = open_recorder(&r, &p, 2);
    if (failed) return failed;
    SET(calls, 0);
    CHECK((*r.queue)->RegisterCallback(r.queue, give_again, &calls) == OK);
    give_again(r.queue, &calls);
    CHECK((*r.record)->SetRecordState(r.record, 3) == OK);
    if (i % 10 == 0) WAIT(GET(calls) > 3);
    usleep(i % 5 * 4000);
    if (i % 2) CHECK((*r.record)->SetRecordState(r.record, STOPPED) == OK);
    close_recording(&r);
    const int after = GET(calls);
    if (i % 10 == 0) {
      usleep(30000);
      CHECK(GET(calls) == after);  // none after Destroy
    }
  }
  return 0;
}
