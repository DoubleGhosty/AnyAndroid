// libnativerecord.so: an activity without Java code (android.app.NativeActivity) whose thread records the microphone as
// games and call engines do: by AAudio, from a data callback at low latency; by OpenSL ES, into the buffers of a queue;
// by blocking reads of AAudio, until what it reads is silence. It measures what it hears, and first asks until it may:
// without the RECORD_AUDIO permission the system gives it nothing. The platform's functions are declared here
// (SLES/OpenSLES.h, OpenSLES_Android*.h, aaudio/AAudio.h), without the NDK's headers. Built by samples/CMakeLists.txt.
#include <stddef.h>
#include <stdint.h>

extern int __android_log_print(int prio, const char* tag, const char* fmt, ...);
extern int pthread_create(long* thread, const void* attr, void* (*fn)(void*), void* arg);
extern long pthread_self(void);
extern int usleep(unsigned microseconds);
extern int creat(const char* path, unsigned mode);
extern int close(int fd);
extern int snprintf(char* to, size_t size, const char* fmt, ...);
#define LOG(...) __android_log_print(4 /* INFO */, "native-record", __VA_ARGS__)

typedef struct ANativeActivity {
  void *callbacks, *vm, *env, *clazz;
  const char* internalDataPath;
} ANativeActivity;

// What is heard of one channel: its frequency by the zeros it crosses, its peak out of 32768.
struct heard {
  int frames, wanted, skipped;  // the first ones are not measured
  int before, first, last, crossings, peak;
  int calls, other_thread;
  long thread;
  volatile int ended;
};
static void listen(struct heard* h, int skipped, int wanted) {
  *h = (struct heard){0};
  h->skipped = skipped;
  h->wanted = wanted;
  h->first = -1;
  h->thread = pthread_self();
}
static void called(struct heard* h) {
  h->calls++;
  if (pthread_self() != h->thread) h->other_thread = 1;
}
static void hear(struct heard* h, int x) {
  if (h->skipped > 0) {
    h->skipped--;
    return;
  }
  if (h->frames >= h->wanted) return;
  if (h->before < 0 && x >= 0) {
    if (h->first < 0) h->first = h->frames;
    else h->crossings++;
    h->last = h->frames;
  }
  if (x > h->peak) h->peak = x;
  if (-x > h->peak) h->peak = -x;
  h->before = x;
  h->frames++;
}
static int hertz(const struct heard* h, int rate) {
  return h->crossings == 0 ? 0 : (int)(((int64_t)h->crossings * rate + (h->last - h->first) / 2) / (h->last - h->first));
}

// --- AAudio ---------------------------------------------------------------------------------------

typedef struct AAudioStreamBuilder AAudioStreamBuilder;
typedef struct AAudioStream AAudioStream;
extern int32_t AAudio_createStreamBuilder(AAudioStreamBuilder**);
extern const char* AAudio_convertResultToText(int32_t);
extern const char* AAudio_convertStreamStateToText(int32_t);
extern void AAudioStreamBuilder_setPerformanceMode(AAudioStreamBuilder*, int32_t);
extern void AAudioStreamBuilder_setDirection(AAudioStreamBuilder*, int32_t);
extern void AAudioStreamBuilder_setSampleRate(AAudioStreamBuilder*, int32_t);
extern void AAudioStreamBuilder_setFormat(AAudioStreamBuilder*, int32_t);
extern void AAudioStreamBuilder_setChannelCount(AAudioStreamBuilder*, int32_t);
extern void AAudioStreamBuilder_setDataCallback(AAudioStreamBuilder*, int32_t (*)(AAudioStream*, void*, void*, int32_t), void*);
extern int32_t AAudioStreamBuilder_openStream(AAudioStreamBuilder*, AAudioStream**);
extern int32_t AAudioStreamBuilder_delete(AAudioStreamBuilder*);
extern int32_t AAudioStream_requestStart(AAudioStream*);
extern int32_t AAudioStream_requestStop(AAudioStream*);
extern int32_t AAudioStream_close(AAudioStream*);
extern int32_t AAudioStream_waitForStateChange(AAudioStream*, int32_t, int32_t*, int64_t);
extern int32_t AAudioStream_read(AAudioStream*, void*, int32_t, int64_t);
extern int32_t AAudioStream_getSampleRate(AAudioStream*);
extern int32_t AAudioStream_getChannelCount(AAudioStream*);
extern int32_t AAudioStream_getFormat(AAudioStream*);
extern int32_t AAudioStream_getInputPreset(AAudioStream*);
extern int32_t AAudioStream_getPerformanceMode(AAudioStream*);
extern int32_t AAudioStream_getFramesPerBurst(AAudioStream*);

static AAudioStreamBuilder* input(void) {
  AAudioStreamBuilder* builder;
  AAudio_createStreamBuilder(&builder);
  AAudioStreamBuilder_setDirection(builder, 1 /* INPUT */);
  return builder;
}

static int32_t take(AAudioStream* stream, void* context, void* audio, int32_t frames) {
  struct heard* h = context;
  called(h);
  for (int i = 0; i < frames; i++) hear(h, (int)(((float*)audio)[i * 2] * 32768));
  return h->frames >= h->wanted;  // STOP
}

static void aaudio_callback(void) {
  struct heard h;
  AAudioStream* stream;
  AAudioStreamBuilder* builder = input();
  listen(&h, 4800, 24000);
  AAudioStreamBuilder_setPerformanceMode(builder, 12 /* LOW_LATENCY */);
  AAudioStreamBuilder_setDataCallback(builder, take, &h);
  int32_t result = AAudioStreamBuilder_openStream(builder, &stream);
  AAudioStreamBuilder_delete(builder);
  if (result != 0) {
    LOG("AAudio : %s", AAudio_convertResultToText(result));
    return;
  }
  LOG("AAudio : %d Hz, %d canaux, format %d, source %d, performance %d, rafale %d", AAudioStream_getSampleRate(stream),
      AAudioStream_getChannelCount(stream), AAudioStream_getFormat(stream), AAudioStream_getInputPreset(stream),
      AAudioStream_getPerformanceMode(stream), AAudioStream_getFramesPerBurst(stream));
  result = AAudioStream_requestStart(stream);
  int32_t state = 3 /* STARTING */;
  while (result == 0 && state != 10 /* STOPPED */ && AAudioStream_waitForStateChange(stream, state, &state, 5000000000) == 0) {}
  LOG("AAudio : rappel : départ %d, %s, autre fil %d : %d trames, %d Hz, crête %d", result, AAudio_convertStreamStateToText(state),
      h.other_thread, h.frames, hertz(&h, 48000), h.peak);
  AAudioStream_close(stream);
}

// 100 ms at a time: the sound, then, once the system no longer lets it be heard, silence.
static void aaudio_read(void) {
  static int16_t block[1600];
  struct heard h;
  AAudioStream* stream;
  AAudioStreamBuilder* builder = input();
  AAudioStreamBuilder_setSampleRate(builder, 16000);
  AAudioStreamBuilder_setChannelCount(builder, 1);
  AAudioStreamBuilder_setFormat(builder, 1 /* PCM_I16 */);
  int32_t result = AAudioStreamBuilder_openStream(builder, &stream);
  AAudioStreamBuilder_delete(builder);
  if (result != 0 || AAudioStream_requestStart(stream) != 0) {
    LOG("AAudio : lecture refusée");
    return;
  }
  AAudioStream_read(stream, block, 1600, 1000000000);
  for (int i = 0; i < 200; i++) {
    listen(&h, 0, 1600);
    result = AAudioStream_read(stream, block, 1600, 1000000000);
    for (int f = 0; f < result; f++) hear(&h, block[f]);
    if (i == 0) LOG("AAudio : lecture : %d trames, %d Hz, crête %d", result, hertz(&h, 16000), h.peak);
    if (result != 1600 || h.peak == 0) break;
  }
  LOG("AAudio : lecture : enfin %d trames, crête %d", result, h.peak);
  AAudioStream_requestStop(stream);
  AAudioStream_close(stream);
}

// --- OpenSL ES ------------------------------------------------------------------------------------

typedef const void* SLInterfaceID;
extern const SLInterfaceID SL_IID_ENGINE, SL_IID_RECORD, SL_IID_ANDROIDSIMPLEBUFFERQUEUE, SL_IID_ANDROIDCONFIGURATION;
typedef const struct Object_* const* SLObjectItf;
struct Object_ {
  uint32_t (*Realize)(SLObjectItf, uint32_t async);
  void *Resume, *GetState;
  uint32_t (*GetInterface)(SLObjectItf, SLInterfaceID, void*);
  void *RegisterCallback, *AbortAsyncOperation;
  void (*Destroy)(SLObjectItf);
};
typedef struct { void *locator, *format; } SLDataSource;
typedef const struct Engine_* const* SLEngineItf;
struct Engine_ {
  void *CreateLEDDevice, *CreateVibraDevice, *CreateAudioPlayer;
  uint32_t (*CreateAudioRecorder)(SLEngineItf, SLObjectItf*, SLDataSource*, SLDataSource*, uint32_t, const SLInterfaceID*, const uint32_t*);
};
typedef const struct Record_* const* SLRecordItf;
struct Record_ {
  uint32_t (*SetRecordState)(SLRecordItf, uint32_t);
};
typedef const struct Queue_* const* SLBufferQueueItf;
struct Queue_ {
  uint32_t (*Enqueue)(SLBufferQueueItf, const void*, uint32_t);
  void *Clear, *GetState;
  uint32_t (*RegisterCallback)(SLBufferQueueItf, void (*)(SLBufferQueueItf, void*), void*);
};
typedef const struct Configuration_* const* SLConfigurationItf;
struct Configuration_ {
  uint32_t (*SetConfiguration)(SLConfigurationItf, const char*, const void*, uint32_t);
};
extern uint32_t slCreateEngine(SLObjectItf*, uint32_t, const void*, uint32_t, const SLInterfaceID*, const uint32_t*);

static int16_t buffers[2][160];
static void filled(SLBufferQueueItf queue, void* context) {
  struct heard* h = context;
  int16_t* buffer = buffers[h->calls % 2];
  called(h);
  for (int i = 0; i < 160; i++) hear(h, buffer[i]);
  if (h->frames >= h->wanted) h->ended = 1;
  else (*queue)->Enqueue(queue, buffer, sizeof buffers[0]);
}

// The result of Realize, which asks the system; `say`: records too.
static uint32_t opensl(int say) {
  struct heard h;
  SLObjectItf engine, recorder;
  SLEngineItf e;
  SLRecordItf record;
  SLBufferQueueItf queue;
  SLConfigurationItf configuration;
  slCreateEngine(&engine, 0, NULL, 0, NULL, NULL);
  (*engine)->Realize(engine, 0);
  (*engine)->GetInterface(engine, SL_IID_ENGINE, &e);
  struct { uint32_t type, device_type, device_id; const void* device; } from = {3 /* IODEVICE */, 1 /* AUDIOINPUT */, 0xFFFFFFFF, NULL};
  struct { uint32_t type, buffers; } to = {0x800007BD /* ANDROIDSIMPLEBUFFERQUEUE */, 2};
  struct { uint32_t type, channels, rate, bits, container, mask, endianness; } pcm = {2, 1, 16000000, 16, 16, 4, 2};
  SLDataSource source = {&from, NULL}, sink = {&to, &pcm};
  const SLInterfaceID ids[] = {SL_IID_ANDROIDSIMPLEBUFFERQUEUE, SL_IID_ANDROIDCONFIGURATION};
  const uint32_t required[] = {1, 1}, preset = 2 /* CAMCORDER */;
  uint32_t r = (*e)->CreateAudioRecorder(e, &recorder, &source, &sink, 2, ids, required);
  if (r != 0) {
    LOG("OpenSL ES : pas d'enregistreur, %u", r);
    return r;
  }
  (*recorder)->GetInterface(recorder, SL_IID_ANDROIDCONFIGURATION, &configuration);
  r = (*configuration)->SetConfiguration(configuration, "androidRecordingPreset", &preset, sizeof preset);
  if (r == 0) r = (*recorder)->Realize(recorder, 0);
  if (r == 0 && say) {
    listen(&h, 1600, 8000);
    (*recorder)->GetInterface(recorder, SL_IID_RECORD, &record);
    (*recorder)->GetInterface(recorder, SL_IID_ANDROIDSIMPLEBUFFERQUEUE, &queue);
    (*queue)->RegisterCallback(queue, filled, &h);
    for (int i = 0; i < 2; i++) (*queue)->Enqueue(queue, buffers[i], sizeof buffers[0]);
    r = (*record)->SetRecordState(record, 3 /* RECORDING */);
    for (int i = 0; i < 2000 && !h.ended; i++) usleep(5000);
    (*record)->SetRecordState(record, 1 /* STOPPED */);
    LOG("OpenSL ES : départ %u, %d appels, autre fil %d : %d trames, %d Hz, crête %d", r, h.calls, h.other_thread, h.frames,
        hertz(&h, 16000), h.peak);
  }
  (*recorder)->Destroy(recorder);
  (*engine)->Destroy(engine);
  return r;
}

static char refused[512];  // made once both were refused: the permission may come

static void* run(void* unused) {
  AAudioStream* stream;
  AAudioStreamBuilder* builder = input();
  int32_t result = AAudioStreamBuilder_openStream(builder, &stream);
  LOG("sans la permission : AAudio %s, OpenSL ES %u", AAudio_convertResultToText(result), opensl(0));
  close(creat(refused, 0600));
  for (int i = 0; i < 400 && result != 0; i++) {
    usleep(50000);
    result = AAudioStreamBuilder_openStream(builder, &stream);
  }
  AAudioStreamBuilder_delete(builder);
  if (result == 0) {
    AAudioStream_close(stream);
    aaudio_callback();
    opensl(1);
    aaudio_read();
  }
  LOG("fin");
  return NULL;
}

__attribute__((visibility("default"))) void ANativeActivity_onCreate(ANativeActivity* activity, void* state, size_t size) {
  snprintf(refused, sizeof refused, "%s/refus", activity->internalDataPath);
  long thread;
  pthread_create(&thread, NULL, run, NULL);
}
