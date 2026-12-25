// libnativesound.so: an activity without Java code (android.app.NativeActivity) whose thread plays 440 Hz
// by OpenSL ES, as games did before AAudio and as Oboe still does on old phones: a player on the output
// mix, fed by the callback of its buffer queue; then by AAudio, from a data callback at low latency and by
// blocking writes. Once
// everything was played the thread draws the window, white: the only picture of the application, which
// whoever drives it waits for. The platform's functions are declared here
// (SLES/OpenSLES.h, OpenSLES_Android.h, aaudio/AAudio.h), without the NDK's headers. Built by samples/CMakeLists.txt.
#include <stddef.h>
#include <stdint.h>

extern int __android_log_print(int prio, const char* tag, const char* fmt, ...);
extern int pthread_create(long* thread, const void* attr, void* (*fn)(void*), void* arg);
extern long pthread_self(void);
extern int usleep(unsigned microseconds);
#define LOG(...) __android_log_print(4 /* INFO */, "native-sound", __VA_ARGS__)

typedef struct ANativeWindow ANativeWindow;
typedef struct ANativeActivity ANativeActivity;
typedef struct {
  void *onStart, *onResume, *onSaveInstanceState, *onPause, *onStop, *onDestroy, *onWindowFocusChanged;
  void (*onNativeWindowCreated)(ANativeActivity*, ANativeWindow*);
} ANativeActivityCallbacks;
struct ANativeActivity {
  ANativeActivityCallbacks* callbacks;
};
typedef struct {
  int32_t width, height, stride, format;
  void* bits;
  uint32_t reserved[6];
} ANativeWindow_Buffer;
extern int32_t ANativeWindow_setBuffersGeometry(ANativeWindow*, int32_t, int32_t, int32_t);
extern int32_t ANativeWindow_lock(ANativeWindow*, ANativeWindow_Buffer*, void*);
extern int32_t ANativeWindow_unlockAndPost(ANativeWindow*);

// 440 Hz at 48000 Hz and half the scale, a sample at a time: x(n+1) = 2 cos(w) x(n) - x(n-1).
struct tone {
  double x, before;
  int left;  // frames
  long thread;
  int other_thread, calls;
  volatile int ended;
};
static void tone_start(struct tone* t, int frames) {
  t->x = 0;
  t->before = -0.5 * 0.057564027; // sin(w)
  t->left = frames;
  t->thread = pthread_self();
}
static double tone_next(struct tone* t) {
  const double x = t->x;
  t->x = 2 * 0.99834181 * x - t->before;
  t->before = x;
  return x;
}
static void tone_called(struct tone* t) {
  t->calls++;
  if (pthread_self() != t->thread) t->other_thread = 1;
}

// --- OpenSL ES ------------------------------------------------------------------------------------

typedef const void* SLInterfaceID;
extern const SLInterfaceID SL_IID_ENGINE, SL_IID_PLAY, SL_IID_ANDROIDSIMPLEBUFFERQUEUE;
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
  void *CreateLEDDevice, *CreateVibraDevice;
  uint32_t (*CreateAudioPlayer)(SLEngineItf, SLObjectItf*, SLDataSource*, SLDataSource*, uint32_t, const SLInterfaceID*, const uint32_t*);
  uint32_t (*CreateAudioRecorder)(SLEngineItf, SLObjectItf*, SLDataSource*, SLDataSource*, uint32_t, const SLInterfaceID*, const uint32_t*);
  void *CreateMidiPlayer, *CreateListener, *Create3DGroup;
  uint32_t (*CreateOutputMix)(SLEngineItf, SLObjectItf*, uint32_t, const SLInterfaceID*, const uint32_t*);
};
typedef const struct Play_* const* SLPlayItf;
struct Play_ {
  uint32_t (*SetPlayState)(SLPlayItf, uint32_t);
  void *GetPlayState, *GetDuration, *GetPosition;
  uint32_t (*RegisterCallback)(SLPlayItf, void (*)(SLPlayItf, void*, uint32_t), void*);
  uint32_t (*SetCallbackEventsMask)(SLPlayItf, uint32_t);
};
typedef const struct Queue_* const* SLBufferQueueItf;
struct Queue_ {
  uint32_t (*Enqueue)(SLBufferQueueItf, const void*, uint32_t);
  void *Clear, *GetState;
  uint32_t (*RegisterCallback)(SLBufferQueueItf, void (*)(SLBufferQueueItf, void*), void*);
};
extern uint32_t slCreateEngine(SLObjectItf*, uint32_t, const void*, uint32_t, const SLInterfaceID*, const uint32_t*);

static int16_t buffers[2][480];
static void more(SLBufferQueueItf queue, void* context) {
  struct tone* t = context;
  tone_called(t);
  if (t->left == 0) return;
  int16_t* buffer = buffers[t->calls % 2];
  for (int i = 0; i < 480; i++) buffer[i] = (int16_t)(tone_next(t) * 32767);
  t->left -= 480;
  (*queue)->Enqueue(queue, buffer, sizeof buffers[0]);
}
static void play_event(SLPlayItf play, void* context, uint32_t event) {
  if (event == 1) ((struct tone*)context)->ended = 1;  // SL_PLAYEVENT_HEADATEND
}

static void opensl(void) {
  struct tone t = {0};
  SLObjectItf engine, mix, player = NULL, recorder;
  SLEngineItf e;
  SLPlayItf play;
  SLBufferQueueItf queue;
  uint32_t r[8];
  r[0] = slCreateEngine(&engine, 0, NULL, 0, NULL, NULL);
  r[1] = (*engine)->Realize(engine, 0);
  r[2] = (*engine)->GetInterface(engine, SL_IID_ENGINE, &e);
  r[3] = (*e)->CreateOutputMix(e, &mix, 0, NULL, NULL);
  r[4] = (*mix)->Realize(mix, 0);
  struct { uint32_t type, buffers; } from = {0x800007BD /* ANDROIDSIMPLEBUFFERQUEUE */, 2};
  struct { uint32_t type, channels, rate, bits, container, mask, endianness; } pcm = {2, 1, 48000000, 16, 16, 4, 2};
  struct { uint32_t type; SLObjectItf mix; } to = {4 /* OUTPUTMIX */, mix};
  SLDataSource source = {&from, &pcm}, sink = {&to, NULL};
  const SLInterfaceID ids[] = {SL_IID_ANDROIDSIMPLEBUFFERQUEUE};
  const uint32_t required[] = {1};
  r[5] = (*e)->CreateAudioPlayer(e, &player, &source, &sink, 1, ids, required);
  if (r[5] == 0) {
    r[6] = (*player)->Realize(player, 0);
    r[7] = (*player)->GetInterface(player, SL_IID_PLAY, &play) + (*player)->GetInterface(player, SL_IID_ANDROIDSIMPLEBUFFERQUEUE, &queue);
  }
  LOG("OpenSL ES : moteur %u %u %u, mixeur %u %u, lecteur %u %u %u", r[0], r[1], r[2], r[3], r[4], r[5], r[6], r[7]);
  LOG("OpenSL ES : enregistrement %u", (*e)->CreateAudioRecorder(e, &recorder, NULL, NULL, 0, NULL, NULL));
  (*queue)->RegisterCallback(queue, more, &t);
  (*play)->RegisterCallback(play, play_event, &t);
  (*play)->SetCallbackEventsMask(play, 1);
  tone_start(&t, 48000 / 4);
  more(queue, &t);
  more(queue, &t);
  (*play)->SetPlayState(play, 3 /* PLAYING */);
  while (!t.ended) usleep(5000);
  usleep(200000);  // what the track still holds
  (*player)->Destroy(player);
  (*mix)->Destroy(mix);
  (*engine)->Destroy(engine);
  LOG("OpenSL ES : joué, %d appels, autre fil %d", t.calls, t.other_thread);
}

// --- AAudio ---------------------------------------------------------------------------------------

typedef struct AAudioStreamBuilder AAudioStreamBuilder;
typedef struct AAudioStream AAudioStream;
extern int32_t AAudio_createStreamBuilder(AAudioStreamBuilder**);
extern const char* AAudio_convertResultToText(int32_t);
extern const char* AAudio_convertStreamStateToText(int32_t);
extern void AAudioStreamBuilder_setPerformanceMode(AAudioStreamBuilder*, int32_t);
extern void AAudioStreamBuilder_setSharingMode(AAudioStreamBuilder*, int32_t);
extern void AAudioStreamBuilder_setDirection(AAudioStreamBuilder*, int32_t);
extern void AAudioStreamBuilder_setFormat(AAudioStreamBuilder*, int32_t);
extern void AAudioStreamBuilder_setChannelCount(AAudioStreamBuilder*, int32_t);
extern void AAudioStreamBuilder_setDataCallback(AAudioStreamBuilder*, int32_t (*)(AAudioStream*, void*, void*, int32_t), void*);
extern int32_t AAudioStreamBuilder_openStream(AAudioStreamBuilder*, AAudioStream**);
extern int32_t AAudioStreamBuilder_delete(AAudioStreamBuilder*);
extern int32_t AAudioStream_requestStart(AAudioStream*);
extern int32_t AAudioStream_requestStop(AAudioStream*);
extern int32_t AAudioStream_close(AAudioStream*);
extern int32_t AAudioStream_waitForStateChange(AAudioStream*, int32_t, int32_t*, int64_t);
extern int32_t AAudioStream_write(AAudioStream*, const void*, int32_t, int64_t);
extern int32_t AAudioStream_getSampleRate(AAudioStream*);
extern int32_t AAudioStream_getChannelCount(AAudioStream*);
extern int32_t AAudioStream_getFormat(AAudioStream*);
extern int32_t AAudioStream_getSharingMode(AAudioStream*);
extern int32_t AAudioStream_getPerformanceMode(AAudioStream*);
extern int32_t AAudioStream_getFramesPerBurst(AAudioStream*);
extern int32_t AAudioStream_getBufferCapacityInFrames(AAudioStream*);
extern int64_t AAudioStream_getFramesWritten(AAudioStream*);
extern int64_t AAudioStream_getFramesRead(AAudioStream*);

static int32_t more_float(AAudioStream* stream, void* context, void* audio, int32_t frames) {
  struct tone* t = context;
  tone_called(t);
  if (t->left <= 0) return 1;  // STOP: this buffer is dropped
  for (int i = 0; i < frames; i++) ((float*)audio)[i * 2] = ((float*)audio)[i * 2 + 1] = (float)tone_next(t);
  t->left -= frames;
  return 0;
}

static int32_t until_stopped(AAudioStream* stream) {
  int32_t state = 3 /* STARTING */;
  while (state != 10 /* STOPPED */ && AAudioStream_waitForStateChange(stream, state, &state, 5000000000) == 0) {}
  usleep(200000);  // what the track still holds
  return state;
}

static void aaudio(void) {
  struct tone t = {0};
  AAudioStreamBuilder* builder;
  AAudioStream* stream;
  AAudio_createStreamBuilder(&builder);
  AAudioStreamBuilder_setPerformanceMode(builder, 12 /* LOW_LATENCY */);
  AAudioStreamBuilder_setSharingMode(builder, 0 /* EXCLUSIVE */);
  AAudioStreamBuilder_setDataCallback(builder, more_float, &t);
  int32_t result = AAudioStreamBuilder_openStream(builder, &stream);
  LOG("AAudio : %s, %d Hz, %d canaux, format %d, partage %d, performance %d, rafale %d, capacité %d", AAudio_convertResultToText(result),
      AAudioStream_getSampleRate(stream), AAudioStream_getChannelCount(stream), AAudioStream_getFormat(stream),
      AAudioStream_getSharingMode(stream), AAudioStream_getPerformanceMode(stream), AAudioStream_getFramesPerBurst(stream),
      AAudioStream_getBufferCapacityInFrames(stream));
  tone_start(&t, 48000 / 4);
  result = AAudioStream_requestStart(stream);
  const char* state = AAudio_convertStreamStateToText(until_stopped(stream));
  LOG("AAudio : rappel : départ %d, %s, %d appels, autre fil %d, trames %d/%d, fermeture %d", result, state, t.calls, t.other_thread,
      (int)AAudioStream_getFramesRead(stream), (int)AAudioStream_getFramesWritten(stream), AAudioStream_close(stream));

  AAudioStreamBuilder_setDataCallback(builder, NULL, NULL);
  AAudioStreamBuilder_setFormat(builder, 1 /* PCM_I16 */);
  AAudioStreamBuilder_setChannelCount(builder, 1);
  AAudioStreamBuilder_openStream(builder, &stream);
  AAudioStream_requestStart(stream);
  tone_start(&t, 48000 / 4);
  for (; t.left > 0; t.left -= 480) {
    for (int i = 0; i < 480; i++) buffers[0][i] = (int16_t)(tone_next(&t) * 32767);
    result = AAudioStream_write(stream, buffers[0], 480, 1000000000);
  }
  AAudioStream_requestStop(stream);
  state = AAudio_convertStreamStateToText(until_stopped(stream));
  LOG("AAudio : écriture : %d, %s, trames %d/%d, fermeture %d", result, state, (int)AAudioStream_getFramesRead(stream),
      (int)AAudioStream_getFramesWritten(stream), AAudioStream_close(stream));
  AAudioStreamBuilder_setDirection(builder, 1 /* INPUT */);
  LOG("AAudio : enregistrement %s", AAudio_convertResultToText(AAudioStreamBuilder_openStream(builder, &stream)));
  AAudioStreamBuilder_delete(builder);
}

static ANativeWindow* volatile shown;
static void on_window(ANativeActivity* activity, ANativeWindow* window) { shown = window; }

static void* run(void* unused) {
  opensl();
  aaudio();
  while (!shown) usleep(5000);
  ANativeWindow_setBuffersGeometry(shown, 0, 0, 1 /* RGBA_8888 */);
  ANativeWindow_Buffer b;
  if (ANativeWindow_lock(shown, &b, NULL) == 0) {
    for (int64_t i = 0; i < (int64_t)b.stride * b.height; i++) ((uint32_t*)b.bits)[i] = 0xFFFFFFFF;
    LOG("fin");
    ANativeWindow_unlockAndPost(shown);
  }
  return NULL;
}

__attribute__((visibility("default"))) void ANativeActivity_onCreate(ANativeActivity* activity, void* state, size_t size) {
  long thread;
  activity->callbacks->onNativeWindowCreated = on_window;
  pthread_create(&thread, NULL, run, NULL);
}
