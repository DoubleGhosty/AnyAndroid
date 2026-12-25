// libnativevideo.so of the native-video sample: a video shown in the window of an activity without
// Java code, as a game shows its introduction. AMediaCodec is configured with the ANativeWindow,
// pictures are released with the time to show them (AMediaCodec_releaseOutputBufferAtTime) or at
// once, and AMediaCodec_setOnFrameRenderedCallback tells which ones were. The clip of the assets is
// an H.264 stream (three pictures of 96x64), cut at its access unit delimiters. The last picture
// stays in the window. For x86_64 and arm64-v8a, built by clang and lld without the NDK; the
// declarations are those of its headers.
#include <stddef.h>
#include <stdint.h>

typedef struct AAssetManager AAssetManager;
typedef struct AAsset AAsset;
typedef struct ANativeWindow ANativeWindow;
typedef struct ANativeActivity ANativeActivity;
typedef struct {
  void (*onStart)(ANativeActivity*);
  void (*onResume)(ANativeActivity*);
  void* (*onSaveInstanceState)(ANativeActivity*, size_t*);
  void (*onPause)(ANativeActivity*);
  void (*onStop)(ANativeActivity*);
  void (*onDestroy)(ANativeActivity*);
  void (*onWindowFocusChanged)(ANativeActivity*, int);
  void (*onNativeWindowCreated)(ANativeActivity*, ANativeWindow*);
} ANativeActivityCallbacks;  // the others are not set
struct ANativeActivity {
  ANativeActivityCallbacks* callbacks;
  void* vm;
  void* env;
  void* clazz;
  const char* internalDataPath;
  const char* externalDataPath;
  int32_t sdkVersion;
  void* instance;
  AAssetManager* assetManager;
  const char* obbPath;
};
extern AAsset* AAssetManager_open(AAssetManager*, const char*, int);
extern const void* AAsset_getBuffer(AAsset*);
extern long AAsset_getLength(AAsset*);
extern int32_t ANativeWindow_getWidth(ANativeWindow*);
extern int32_t ANativeWindow_getHeight(ANativeWindow*);

typedef int32_t media_status_t;
typedef struct AMediaFormat AMediaFormat;
typedef struct AMediaCodec AMediaCodec;
typedef struct {
  int32_t offset;
  int32_t size;
  int64_t presentationTimeUs;
  uint32_t flags;
} AMediaCodecBufferInfo;
typedef void (*AMediaCodecOnFrameRendered)(AMediaCodec*, void*, int64_t, int64_t);
enum { FLAG_END_OF_STREAM = 4, OUTPUT_FORMAT_CHANGED = -2 };

extern AMediaFormat* AMediaFormat_new(void);
extern media_status_t AMediaFormat_delete(AMediaFormat*);
extern const char* AMediaFormat_toString(AMediaFormat*);
extern void AMediaFormat_setInt32(AMediaFormat*, const char*, int32_t);
extern void AMediaFormat_setString(AMediaFormat*, const char*, const char*);
extern AMediaCodec* AMediaCodec_createDecoderByType(const char*);
extern media_status_t AMediaCodec_delete(AMediaCodec*);
extern media_status_t AMediaCodec_configure(AMediaCodec*, const AMediaFormat*, ANativeWindow*, void*, uint32_t);
extern media_status_t AMediaCodec_start(AMediaCodec*);
extern media_status_t AMediaCodec_stop(AMediaCodec*);
extern long AMediaCodec_dequeueInputBuffer(AMediaCodec*, int64_t);
extern uint8_t* AMediaCodec_getInputBuffer(AMediaCodec*, size_t, size_t*);
extern media_status_t AMediaCodec_queueInputBuffer(AMediaCodec*, size_t, long, size_t, uint64_t, uint32_t);
extern long AMediaCodec_dequeueOutputBuffer(AMediaCodec*, AMediaCodecBufferInfo*, int64_t);
extern AMediaFormat* AMediaCodec_getOutputFormat(AMediaCodec*);
extern media_status_t AMediaCodec_releaseOutputBuffer(AMediaCodec*, size_t, _Bool);
extern media_status_t AMediaCodec_releaseOutputBufferAtTime(AMediaCodec*, size_t, int64_t);
extern media_status_t AMediaCodec_setOutputSurface(AMediaCodec*, ANativeWindow*);
extern media_status_t AMediaCodec_setOnFrameRenderedCallback(AMediaCodec*, AMediaCodecOnFrameRendered, void*);

extern int __android_log_print(int, const char*, const char*, ...);
extern void* memcpy(void*, const void*, size_t);
struct timespec {
  long tv_sec, tv_nsec;
};
extern int clock_gettime(int, struct timespec*);
typedef struct { int32_t state[10]; } pthread_mutex_t;
typedef struct { int32_t state[12]; } pthread_cond_t;
extern int pthread_create(long*, const void*, void* (*)(void*), void*);
extern int pthread_mutex_lock(pthread_mutex_t*);
extern int pthread_mutex_unlock(pthread_mutex_t*);
extern int pthread_cond_wait(pthread_cond_t*, pthread_mutex_t*);
extern int pthread_cond_signal(pthread_cond_t*);
extern long pthread_self(void);

#define LOG(...) __android_log_print(4, "native-video", __VA_ARGS__)

static struct {
  AAssetManager* assets;
  ANativeWindow* window;
  pthread_mutex_t lock;
  pthread_cond_t changed;
  int rendered, ordered, on_time, other_thread;
  int64_t last_picture, last_time, due[3];
  long decoder_thread;
} app = {.ordered = 1, .on_time = 1, .last_picture = -1};

static int64_t now(void) {
  struct timespec t;
  clock_gettime(1 /* CLOCK_MONOTONIC */, &t);
  return t.tv_sec * 1000000000LL + t.tv_nsec;
}

static void on_rendered(AMediaCodec* codec, void* data, int64_t media_us, int64_t system_nanos) {
  pthread_mutex_lock(&app.lock);
  app.rendered++;
  app.ordered &= media_us > app.last_picture && system_nanos > app.last_time && system_nanos <= now();
  app.on_time &= system_nanos >= app.due[media_us / 100000];
  app.last_picture = media_us;
  app.last_time = system_nanos;
  app.other_thread = pthread_self() != app.decoder_thread;
  pthread_cond_signal(&app.changed);
  pthread_mutex_unlock(&app.lock);
}

// The end of the access unit that begins at `at`: the next delimiter (00 00 00 01 09).
static long unit_end(const uint8_t* data, long size, long at) {
  for (long i = at + 5; i + 5 <= size; ++i) {
    if (!data[i] && !data[i + 1] && !data[i + 2] && data[i + 3] == 1 && (data[i + 4] & 0x1F) == 9) return i;
  }
  return size;
}

static void* play(void* unused) {
  app.decoder_thread = pthread_self();
  AMediaCodec* codec = AMediaCodec_createDecoderByType("video/avc");
  if (!codec) {
    LOG("[SKIP] pas de décodeur H.264 (Media Foundation)");
    return NULL;
  }
  AAsset* asset = AAssetManager_open(app.assets, "clip.h264", 0);
  const uint8_t* data = AAsset_getBuffer(asset);
  const long size = AAsset_getLength(asset);
  AMediaFormat* format = AMediaFormat_new();
  AMediaFormat_setString(format, "mime", "video/avc");
  AMediaFormat_setInt32(format, "width", 96);
  AMediaFormat_setInt32(format, "height", 64);
  media_status_t callback = AMediaCodec_setOnFrameRenderedCallback(codec, on_rendered, NULL);
  media_status_t configured = AMediaCodec_configure(codec, format, app.window, NULL, 0);
  media_status_t started = AMediaCodec_start(codec);
  // Another surface: the same window here; none is refused.
  media_status_t same = AMediaCodec_setOutputSurface(codec, app.window);
  media_status_t none = AMediaCodec_setOutputSurface(codec, NULL);
  long at = 0;
  int fed = 0, count = 0, announced = 0, released = 0;
  for (;;) {
    if (fed <= 3) {
      long in = AMediaCodec_dequeueInputBuffer(codec, 2000);
      if (in >= 0) {
        size_t capacity = 0;
        uint8_t* buffer = AMediaCodec_getInputBuffer(codec, (size_t)in, &capacity);
        long end = at < size ? unit_end(data, size, at) : at;
        memcpy(buffer, data + at, (size_t)(end - at));
        AMediaCodec_queueInputBuffer(codec, (size_t)in, 0, (size_t)(end - at), (uint64_t)fed * 100000, at < size ? 0 : FLAG_END_OF_STREAM);
        at = end;
        fed++;
      }
    }
    AMediaCodecBufferInfo info;
    long out = AMediaCodec_dequeueOutputBuffer(codec, &info, 2000);
    if (out == OUTPUT_FORMAT_CHANGED && !announced++) {
      AMediaFormat* f = AMediaCodec_getOutputFormat(codec);
      LOG("images : %s", AMediaFormat_toString(f));
      AMediaFormat_delete(f);
    }
    if (out < 0) continue;
    if (info.size > 0) {
      // The first at once, the others 300 ms apart.
      const int64_t time = count == 0 ? 0 : app.due[count - 1] + 300000000;
      app.due[count] = count == 0 ? now() : time;
      released |= count == 0 ? AMediaCodec_releaseOutputBuffer(codec, (size_t)out, 1)
                             : AMediaCodec_releaseOutputBufferAtTime(codec, (size_t)out, time);
      count++;
    } else {
      AMediaCodec_releaseOutputBuffer(codec, (size_t)out, 0);
    }
    if (info.flags & FLAG_END_OF_STREAM) break;
  }
  pthread_mutex_lock(&app.lock);
  while (app.last_picture < 200000) pthread_cond_wait(&app.changed, &app.lock);
  pthread_mutex_unlock(&app.lock);
  media_status_t stopped = AMediaCodec_stop(codec);
  LOG("fenêtre %dx%d ; %d images rendues %d ; montrées %d, dans l'ordre %d, jamais en avance %d, autre fil %d ; surface %d, aucune %d ; "
      "états %d %d %d %d",
      ANativeWindow_getWidth(app.window), ANativeWindow_getHeight(app.window), count, released, app.rendered, app.ordered, app.on_time,
      app.other_thread, same, none, callback, configured, started, stopped);
  AMediaCodec_delete(codec);
  AMediaFormat_delete(format);
  return NULL;
}

static void on_window(ANativeActivity* activity, ANativeWindow* window) {
  long thread;
  if (app.window) return;
  app.window = window;
  pthread_create(&thread, NULL, play, NULL);
}

__attribute__((visibility("default"))) void ANativeActivity_onCreate(ANativeActivity* activity, void* state, size_t size) {
  app.assets = activity->assetManager;
  activity->callbacks->onNativeWindowCreated = on_window;
}
