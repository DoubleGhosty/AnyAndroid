// libnativeencode.so of the native-encode sample: the encoders of libmediandk as a game that records itself uses
// them. A thread encodes twelve pictures given in buffers, twelve drawn in the ANativeWindow of an input surface
// (one of AMediaCodec_createInputSurface, then one of AMediaCodec_createPersistentInputSurface), and a second of a tone
// by the callbacks of an asynchronous codec; each goes to a file by AMediaMuxer, is read back by AMediaExtractor and
// decoded. What it finds is logged; the activity then finishes. For x86_64 and arm64-v8a, built by clang and
// lld without the NDK; the declarations are those of its headers.
#include <stddef.h>
#include <stdint.h>

typedef struct ANativeActivity {
  void* callbacks;
  void* vm;
  void* env;
  void* clazz;
  const char* internalDataPath;
  const char* externalDataPath;
  int32_t sdkVersion;
  void* instance;
  void* assetManager;
  const char* obbPath;
} ANativeActivity;
extern void ANativeActivity_finish(ANativeActivity*);

typedef struct ANativeWindow ANativeWindow;
typedef struct {
  int32_t width, height, stride, format;
  void* bits;
  uint32_t reserved[6];
} ANativeWindow_Buffer;
extern int32_t ANativeWindow_lock(ANativeWindow*, ANativeWindow_Buffer*, void*);
extern int32_t ANativeWindow_unlockAndPost(ANativeWindow*);
extern void ANativeWindow_release(ANativeWindow*);

typedef int32_t media_status_t;
typedef struct AMediaFormat AMediaFormat;
typedef struct AMediaCodec AMediaCodec;
typedef struct AMediaExtractor AMediaExtractor;
typedef struct AMediaMuxer AMediaMuxer;
typedef struct {
  int32_t offset;
  int32_t size;
  int64_t presentationTimeUs;
  uint32_t flags;
} AMediaCodecBufferInfo;
typedef struct {
  void (*onAsyncInputAvailable)(AMediaCodec*, void*, int32_t);
  void (*onAsyncOutputAvailable)(AMediaCodec*, void*, int32_t, AMediaCodecBufferInfo*);
  void (*onAsyncFormatChanged)(AMediaCodec*, void*, AMediaFormat*);
  void (*onAsyncError)(AMediaCodec*, void*, media_status_t, int32_t, const char*);
} AMediaCodecOnAsyncNotifyCallback;
enum { FLAG_KEY = 1, FLAG_CONFIG = 2, FLAG_END = 4, OUTPUT_FORMAT_CHANGED = -2, ENCODE = 1 };
enum { WIDTH = 128, HEIGHT = 96, I420 = 19, SURFACE = 0x7F000789, SAMPLES = 1024, RATE = 44100 };

extern AMediaFormat* AMediaFormat_new(void);
extern media_status_t AMediaFormat_delete(AMediaFormat*);
extern _Bool AMediaFormat_getInt32(AMediaFormat*, const char*, int32_t*);
extern _Bool AMediaFormat_getBuffer(AMediaFormat*, const char*, void**, size_t*);
extern void AMediaFormat_setInt32(AMediaFormat*, const char*, int32_t);
extern void AMediaFormat_setString(AMediaFormat*, const char*, const char*);

extern AMediaCodec* AMediaCodec_createDecoderByType(const char*);
extern AMediaCodec* AMediaCodec_createEncoderByType(const char*);
extern media_status_t AMediaCodec_delete(AMediaCodec*);
extern media_status_t AMediaCodec_configure(AMediaCodec*, const AMediaFormat*, void*, void*, uint32_t);
extern media_status_t AMediaCodec_start(AMediaCodec*);
extern media_status_t AMediaCodec_stop(AMediaCodec*);
extern long AMediaCodec_dequeueInputBuffer(AMediaCodec*, int64_t);
extern uint8_t* AMediaCodec_getInputBuffer(AMediaCodec*, size_t, size_t*);
extern media_status_t AMediaCodec_queueInputBuffer(AMediaCodec*, size_t, long, size_t, uint64_t, uint32_t);
extern long AMediaCodec_dequeueOutputBuffer(AMediaCodec*, AMediaCodecBufferInfo*, int64_t);
extern uint8_t* AMediaCodec_getOutputBuffer(AMediaCodec*, size_t, size_t*);
extern AMediaFormat* AMediaCodec_getOutputFormat(AMediaCodec*);
extern media_status_t AMediaCodec_releaseOutputBuffer(AMediaCodec*, size_t, _Bool);
extern media_status_t AMediaCodec_getName(AMediaCodec*, char**);
extern void AMediaCodec_releaseName(AMediaCodec*, char*);
extern media_status_t AMediaCodec_setAsyncNotifyCallback(AMediaCodec*, AMediaCodecOnAsyncNotifyCallback, void*);
extern media_status_t AMediaCodec_setParameters(AMediaCodec*, const AMediaFormat*);
extern media_status_t AMediaCodec_createInputSurface(AMediaCodec*, ANativeWindow**);
extern media_status_t AMediaCodec_createPersistentInputSurface(ANativeWindow**);
extern media_status_t AMediaCodec_setInputSurface(AMediaCodec*, ANativeWindow*);
extern media_status_t AMediaCodec_signalEndOfInputStream(AMediaCodec*);

extern AMediaExtractor* AMediaExtractor_new(void);
extern media_status_t AMediaExtractor_delete(AMediaExtractor*);
extern media_status_t AMediaExtractor_setDataSourceFd(AMediaExtractor*, int, int64_t, int64_t);
extern AMediaFormat* AMediaExtractor_getTrackFormat(AMediaExtractor*, size_t);
extern media_status_t AMediaExtractor_selectTrack(AMediaExtractor*, size_t);
extern long AMediaExtractor_readSampleData(AMediaExtractor*, uint8_t*, size_t);
extern int64_t AMediaExtractor_getSampleTime(AMediaExtractor*);
extern _Bool AMediaExtractor_advance(AMediaExtractor*);

extern AMediaMuxer* AMediaMuxer_new(int, int);
extern media_status_t AMediaMuxer_delete(AMediaMuxer*);
extern long AMediaMuxer_addTrack(AMediaMuxer*, const AMediaFormat*);
extern media_status_t AMediaMuxer_start(AMediaMuxer*);
extern media_status_t AMediaMuxer_stop(AMediaMuxer*);
extern media_status_t AMediaMuxer_writeSampleData(AMediaMuxer*, size_t, const uint8_t*, const AMediaCodecBufferInfo*);

extern int __android_log_print(int, const char*, const char*, ...);
extern int snprintf(char*, size_t, const char*, ...);
extern int open(const char*, int, ...);
extern long lseek(int, long, int);
extern int close(int);
extern void* memset(void*, int, size_t);
typedef struct { int32_t state[10]; } pthread_mutex_t;
typedef struct { int32_t state[12]; } pthread_cond_t;
extern int pthread_create(long*, const void*, void* (*)(void*), void*);
extern int pthread_mutex_lock(pthread_mutex_t*);
extern int pthread_mutex_unlock(pthread_mutex_t*);
extern int pthread_cond_wait(pthread_cond_t*, pthread_mutex_t*);
extern int pthread_cond_signal(pthread_cond_t*);

#define LOG(...) __android_log_print(4, "native-encode", __VA_ARGS__)

static const char* folder;

// What an encoder gives, into a file.
struct file {
  int fd;
  AMediaMuxer* muxer;
  long track;
  int units, keys, configs, formats, ended, csd;
  media_status_t written;
};

static void file_open(struct file* f, const char* name) {
  char path[512];
  snprintf(path, sizeof path, "%s/%s", folder, name);
  memset(f, 0, sizeof *f);
  f->fd = open(path, 02 | 0100 | 01000, 0600);  // O_RDWR | O_CREAT | O_TRUNC
  f->muxer = AMediaMuxer_new(f->fd, 0);
}
static void file_format(struct file* f, AMediaFormat* format) {
  void* data = NULL;
  size_t size = 0;
  f->formats++;
  f->csd = AMediaFormat_getBuffer(format, "csd-0", &data, &size) && size >= 2;
  f->track = AMediaMuxer_addTrack(f->muxer, format);
  AMediaMuxer_start(f->muxer);
}
static void file_unit(struct file* f, AMediaCodec* codec, long index, const AMediaCodecBufferInfo* info) {
  if (info->flags & FLAG_CONFIG) {
    f->configs++;
  } else if (info->size > 0) {
    size_t size = 0;
    f->units++;
    if (info->flags & FLAG_KEY) f->keys++;
    f->written |= AMediaMuxer_writeSampleData(f->muxer, (size_t)f->track, AMediaCodec_getOutputBuffer(codec, (size_t)index, &size), info);
  }
  if (info->flags & FLAG_END) f->ended = 1;
  AMediaCodec_releaseOutputBuffer(codec, (size_t)index, 0);
}
static void file_close(struct file* f) {
  f->written |= AMediaMuxer_stop(f->muxer);
  AMediaMuxer_delete(f->muxer);
}

// Whatever the encoder has ready.
static void drain(AMediaCodec* codec, struct file* f, int64_t timeout) {
  for (;;) {
    AMediaCodecBufferInfo info;
    long index = AMediaCodec_dequeueOutputBuffer(codec, &info, timeout);
    if (index == OUTPUT_FORMAT_CHANGED) {
      AMediaFormat* format = AMediaCodec_getOutputFormat(codec);
      file_format(f, format);
      AMediaFormat_delete(format);
    } else if (index >= 0) {
      file_unit(f, codec, index, &info);
      if (f->ended) return;
    } else {
      return;
    }
  }
}

// The file through the decoder of its track; the first value of each buffer (a picture's luma, or a sample), and the
// rising zero crossings of a sound.
struct read {
  int buffers, crossings, samples;
  int first[16];
  int64_t last;
};
static void read_back(struct file* f, struct read* r) {
  memset(r, 0, sizeof *r);
  AMediaExtractor* ex = AMediaExtractor_new();
  AMediaExtractor_setDataSourceFd(ex, f->fd, 0, lseek(f->fd, 0, 2));
  AMediaFormat* format = AMediaExtractor_getTrackFormat(ex, 0);
  int32_t rate = 0;
  _Bool sound = AMediaFormat_getInt32(format, "sample-rate", &rate);
  AMediaExtractor_selectTrack(ex, 0);
  AMediaCodec* codec = AMediaCodec_createDecoderByType(sound ? "audio/mp4a-latm" : "video/avc");
  AMediaCodec_configure(codec, format, NULL, NULL, 0);
  AMediaCodec_start(codec);
  int fed = 0, previous = 0;
  for (;;) {
    long in = fed ? -1 : AMediaCodec_dequeueInputBuffer(codec, 2000);
    if (in >= 0) {
      size_t capacity = 0;
      uint8_t* to = AMediaCodec_getInputBuffer(codec, (size_t)in, &capacity);
      long size = AMediaExtractor_readSampleData(ex, to, capacity);
      fed = size < 0;
      AMediaCodec_queueInputBuffer(codec, (size_t)in, 0, fed ? 0 : (size_t)size, fed ? 0 : (uint64_t)AMediaExtractor_getSampleTime(ex),
                                   fed ? FLAG_END : 0);
      AMediaExtractor_advance(ex);
    }
    AMediaCodecBufferInfo info;
    long out = AMediaCodec_dequeueOutputBuffer(codec, &info, 2000);
    if (out == OUTPUT_FORMAT_CHANGED || out == -1) continue;
    if (out < 0) break;
    size_t size = 0;
    const uint8_t* data = AMediaCodec_getOutputBuffer(codec, (size_t)out, &size);
    if (info.size > 0) {
      if (sound) {
        const int16_t* pcm = (const int16_t*)data;
        for (int i = 0; i < info.size / 2; ++i, ++r->samples) {
          // 32768 samples after the encoder's delay.
          if (r->samples >= 4096 && r->samples < 4096 + 32768 && previous < 0 && pcm[i] >= 0) r->crossings++;
          previous = pcm[i];
        }
      } else if (r->buffers < 16) {
        r->first[r->buffers] = data[WIDTH * HEIGHT / 2 + WIDTH / 2];
      }
      r->buffers++;
      r->last = info.presentationTimeUs;
    }
    AMediaCodec_releaseOutputBuffer(codec, (size_t)out, 0);
    if (info.flags & FLAG_END) break;
  }
  AMediaCodec_stop(codec);
  AMediaCodec_delete(codec);
  AMediaFormat_delete(format);
  AMediaExtractor_delete(ex);
  close(f->fd);
}

static AMediaFormat* video(int color) {
  AMediaFormat* f = AMediaFormat_new();
  AMediaFormat_setString(f, "mime", "video/avc");
  AMediaFormat_setInt32(f, "width", WIDTH);
  AMediaFormat_setInt32(f, "height", HEIGHT);
  AMediaFormat_setInt32(f, "color-format", color);
  AMediaFormat_setInt32(f, "bitrate", 400000);
  AMediaFormat_setInt32(f, "frame-rate", 10);
  AMediaFormat_setInt32(f, "i-frame-interval", 10);
  return f;
}

static int near(int a, int b) { return a - b <= 4 && b - a <= 4; }

// The luma of the twelve pictures: `first` for six of them, then `second`.
static int right(const struct read* r, int first, int second) {
  int ok = r->buffers == 12;
  for (int i = 0; i < 12; ++i) ok = ok && near(r->first[i], i < 6 ? first : second);
  return ok;
}

static void buffers(void) {
  AMediaCodec* codec = AMediaCodec_createEncoderByType("video/avc");
  char* name = NULL;
  AMediaCodec_getName(codec, &name);
  LOG("codec %s", name);
  AMediaCodec_releaseName(codec, name);
  AMediaFormat* format = video(I420);
  media_status_t decoding = AMediaCodec_configure(codec, format, NULL, NULL, 0);
  media_status_t configured = AMediaCodec_configure(codec, format, NULL, NULL, ENCODE);
  media_status_t started = AMediaCodec_start(codec);
  struct file f;
  file_open(&f, "tampons.mp4");
  for (int n = 0; n <= 12;) {
    long in = AMediaCodec_dequeueInputBuffer(codec, 2000);
    if (in >= 0) {
      size_t capacity = 0, size = WIDTH * HEIGHT * 3 / 2;
      uint8_t* to = AMediaCodec_getInputBuffer(codec, (size_t)in, &capacity);
      if (n == 8) {
        AMediaFormat* sync = AMediaFormat_new();
        AMediaFormat_setInt32(sync, "request-sync", 0);
        AMediaCodec_setParameters(codec, sync);
        AMediaFormat_delete(sync);
      }
      if (n < 12) {
        memset(to, n < 6 ? 60 : 180, WIDTH * HEIGHT);
        memset(to + WIDTH * HEIGHT, 128, WIDTH * HEIGHT / 2);
      }
      AMediaCodec_queueInputBuffer(codec, (size_t)in, 0, n < 12 ? size : 0, (uint64_t)n * 100000, n < 12 ? 0 : FLAG_END);
      ++n;
    }
    drain(codec, &f, 0);
  }
  while (!f.ended) drain(codec, &f, 100000);
  media_status_t end = AMediaCodec_signalEndOfInputStream(codec);
  AMediaCodec_delete(codec);
  AMediaFormat_delete(format);
  file_close(&f);
  struct read r;
  read_back(&f, &r);
  LOG("tampons : sans le drapeau %d, configure %d, start %d ; %d unités, %d clés, %d configuration, %d format, csd-0 %d, écriture %d ; "
      "%d images relues, la dernière à %d us, teintes tenues %d ; signalEndOfInputStream %d",
      decoding, configured, started, f.units, f.keys, f.configs, f.formats, f.csd, f.written, r.buffers, (int)r.last, right(&r, 60, 180), end);
}

static void window(ANativeWindow* persistent, const char* name) {
  AMediaCodec* codec = AMediaCodec_createEncoderByType("video/avc");
  AMediaFormat* format = video(SURFACE);
  media_status_t configured = AMediaCodec_configure(codec, format, NULL, NULL, ENCODE);
  ANativeWindow* w = persistent;
  media_status_t surface = persistent ? AMediaCodec_setInputSurface(codec, w) : AMediaCodec_createInputSurface(codec, &w);
  AMediaCodec_start(codec);
  long refused = AMediaCodec_dequeueInputBuffer(codec, 0);
  struct file f;
  file_open(&f, name);
  int width = 0, height = 0, drawn = 0;
  for (int n = 0; n < 12; ++n) {
    ANativeWindow_Buffer b;
    if (ANativeWindow_lock(w, &b, NULL) != 0) break;
    width = b.width, height = b.height;
    uint32_t grey = n < 6 ? 0xFF404040u : 0xFFC0C0C0u;
    for (int y = 0; y < b.height; ++y) {
      for (int x = 0; x < b.width; ++x) ((uint32_t*)b.bits)[y * b.stride + x] = grey;
    }
    drawn += ANativeWindow_unlockAndPost(w) == 0;
    drain(codec, &f, 0);
  }
  media_status_t end = AMediaCodec_signalEndOfInputStream(codec);
  while (!f.ended) drain(codec, &f, 100000);
  AMediaCodec_delete(codec);
  AMediaFormat_delete(format);
  if (!persistent) ANativeWindow_release(w);
  file_close(&f);
  struct read r;
  read_back(&f, &r);
  // Greys of 64 and 192, limited range: 71 and 181.
  LOG("%s : configure %d, surface %d, dequeueInputBuffer %d, fenêtre %dx%d, %d images dessinées, fin %d ; %d unités, %d images relues, "
      "teintes tenues %d",
      name, configured, surface, (int)refused, width, height, drawn, end, f.units, r.buffers, right(&r, 71, 181));
}

// The sound, by callbacks: a square wave of 441 Hz (fifty samples up, fifty down).
struct sound {
  struct file f;
  pthread_mutex_t lock;
  pthread_cond_t done;
  int fed, finished, errors;
};
static void sound_input(AMediaCodec* codec, void* data, int32_t index) {
  struct sound* s = data;
  if (s->fed > 43) return;
  size_t capacity = 0;
  int16_t* to = (int16_t*)AMediaCodec_getInputBuffer(codec, (size_t)index, &capacity);
  int end = s->fed == 43;
  for (int i = 0; !end && i < SAMPLES; ++i) to[i] = (s->fed * SAMPLES + i) % 100 < 50 ? 8000 : -8000;
  AMediaCodec_queueInputBuffer(codec, (size_t)index, 0, end ? 0 : SAMPLES * 2, (uint64_t)s->fed * SAMPLES * 1000000 / RATE, end ? FLAG_END : 0);
  s->fed++;
}
static void sound_finish(struct sound* s) {
  pthread_mutex_lock(&s->lock);
  s->finished = 1;
  pthread_cond_signal(&s->done);
  pthread_mutex_unlock(&s->lock);
}
static void sound_output(AMediaCodec* codec, void* data, int32_t index, AMediaCodecBufferInfo* info) {
  struct sound* s = data;
  file_unit(&s->f, codec, index, info);
  if (s->f.ended) sound_finish(s);
}
static void sound_format(AMediaCodec* codec, void* data, AMediaFormat* format) {
  file_format(&((struct sound*)data)->f, format);
  AMediaFormat_delete(format);
}
static void sound_error(AMediaCodec* codec, void* data, media_status_t error, int32_t action, const char* detail) {
  LOG("erreur %d : %s", error, detail);
  ((struct sound*)data)->errors++;
  sound_finish(data);
}

static void sounds(void) {
  static struct sound s;
  file_open(&s.f, "son.m4a");
  AMediaCodec* codec = AMediaCodec_createEncoderByType("audio/mp4a-latm");
  AMediaFormat* format = AMediaFormat_new();
  AMediaFormat_setString(format, "mime", "audio/mp4a-latm");
  AMediaFormat_setInt32(format, "sample-rate", RATE);
  AMediaFormat_setInt32(format, "channel-count", 1);
  AMediaFormat_setInt32(format, "bitrate", 96000);
  AMediaCodecOnAsyncNotifyCallback callbacks = {sound_input, sound_output, sound_format, sound_error};
  AMediaCodec_setAsyncNotifyCallback(codec, callbacks, &s);
  media_status_t configured = AMediaCodec_configure(codec, format, NULL, NULL, ENCODE);
  media_status_t started = AMediaCodec_start(codec);
  pthread_mutex_lock(&s.lock);
  while (!s.finished) pthread_cond_wait(&s.done, &s.lock);
  pthread_mutex_unlock(&s.lock);
  AMediaCodec_delete(codec);
  AMediaFormat_delete(format);
  file_close(&s.f);
  struct read r;
  read_back(&s.f, &r);
  LOG("son : configure %d, start %d, %d configuration, csd-0 %d, erreurs %d, écriture %d ; tout relu %d, 441 Hz %d", configured, started,
      s.f.configs, s.f.csd, s.errors, s.f.written, r.samples >= 43 * SAMPLES, r.crossings >= 326 && r.crossings <= 329);
}

static void* run(void* data) {
  ANativeActivity* activity = data;
  folder = activity->internalDataPath;
  AMediaCodec* avc = AMediaCodec_createEncoderByType("video/avc");
  AMediaCodec* aac = AMediaCodec_createEncoderByType("audio/mp4a-latm");
  AMediaCodec_delete(avc);
  AMediaCodec_delete(aac);
  if (!avc || !aac) {
    LOG("[SKIP] pas d'encodeur H.264 ou AAC (Media Foundation)");
  } else {
    buffers();
    window(NULL, "fenetre.mp4");
    ANativeWindow* persistent = NULL;
    media_status_t made = AMediaCodec_createPersistentInputSurface(&persistent);
    LOG("surface persistante %d", made);
    window(persistent, "persistante-1.mp4");
    window(persistent, "persistante-2.mp4");
    ANativeWindow_release(persistent);
    sounds();
  }
  LOG("fin");
  ANativeActivity_finish(activity);
  return NULL;
}

__attribute__((visibility("default"))) void ANativeActivity_onCreate(ANativeActivity* activity, void* state, size_t size) {
  long thread;
  pthread_create(&thread, NULL, run, activity);
}
