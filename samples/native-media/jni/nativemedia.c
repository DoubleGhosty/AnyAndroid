// libnativemedia.so of the native-media sample: libmediandk as a game or a player without Java code
// uses it. A thread opens the MP4 of the application's assets (a range of the APK's descriptor),
// decodes its pictures with the synchronous calls of AMediaCodec, its sound with the callbacks of
// AMediaCodec_setAsyncNotifyCallback, reads it again through an AMediaDataSource, tries what a
// device without the codec answers, then decodes the pictures of a VP8, a VP9, an AV1, an HEVC, an MPEG-4 and an H.263 file,
// and passes a tone through the AMR encoder and decoder. What it finds is logged; the activity then finishes. For x86_64
// and arm64-v8a, built by clang and lld without the NDK; the declarations are those of its headers.
#include <stddef.h>
#include <stdint.h>

typedef struct AAssetManager AAssetManager;
typedef struct AAsset AAsset;
typedef struct ANativeActivity {
  void* callbacks;
  void* vm;
  void* env;
  void* clazz;
  const char* internalDataPath;
  const char* externalDataPath;
  int32_t sdkVersion;
  void* instance;
  AAssetManager* assetManager;
  const char* obbPath;
} ANativeActivity;
extern void ANativeActivity_finish(ANativeActivity*);
extern AAsset* AAssetManager_open(AAssetManager*, const char*, int);
extern int AAsset_openFileDescriptor(AAsset*, long*, long*);
extern const void* AAsset_getBuffer(AAsset*);
extern long AAsset_getLength(AAsset*);
extern void AAsset_close(AAsset*);

typedef int32_t media_status_t;
typedef struct AMediaFormat AMediaFormat;
typedef struct AMediaCodec AMediaCodec;
typedef struct AMediaExtractor AMediaExtractor;
typedef struct AMediaDataSource AMediaDataSource;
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
enum { FLAG_END_OF_STREAM = 4, TRY_AGAIN_LATER = -1, OUTPUT_FORMAT_CHANGED = -2 };

extern const char* AMEDIAFORMAT_KEY_MIME;
extern const char* AMEDIAFORMAT_KEY_WIDTH;
extern const char* AMEDIAFORMAT_KEY_DURATION;
extern const char* AMEDIAFORMAT_KEY_CSD_0;
extern AMediaFormat* AMediaFormat_new(void);
extern media_status_t AMediaFormat_delete(AMediaFormat*);
extern const char* AMediaFormat_toString(AMediaFormat*);
extern _Bool AMediaFormat_getInt32(AMediaFormat*, const char*, int32_t*);
extern _Bool AMediaFormat_getInt64(AMediaFormat*, const char*, int64_t*);
extern _Bool AMediaFormat_getString(AMediaFormat*, const char*, const char**);
extern _Bool AMediaFormat_getBuffer(AMediaFormat*, const char*, void**, size_t*);
extern void AMediaFormat_setInt32(AMediaFormat*, const char*, int32_t);
extern void AMediaFormat_setFloat(AMediaFormat*, const char*, float);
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

extern AMediaExtractor* AMediaExtractor_new(void);
extern media_status_t AMediaExtractor_delete(AMediaExtractor*);
extern media_status_t AMediaExtractor_setDataSourceFd(AMediaExtractor*, int, int64_t, int64_t);
extern media_status_t AMediaExtractor_setDataSourceCustom(AMediaExtractor*, AMediaDataSource*);
extern size_t AMediaExtractor_getTrackCount(AMediaExtractor*);
extern AMediaFormat* AMediaExtractor_getTrackFormat(AMediaExtractor*, size_t);
extern media_status_t AMediaExtractor_selectTrack(AMediaExtractor*, size_t);
extern long AMediaExtractor_readSampleData(AMediaExtractor*, uint8_t*, size_t);
extern int64_t AMediaExtractor_getSampleTime(AMediaExtractor*);
extern uint32_t AMediaExtractor_getSampleFlags(AMediaExtractor*);
extern media_status_t AMediaExtractor_seekTo(AMediaExtractor*, int64_t, int);
extern _Bool AMediaExtractor_advance(AMediaExtractor*);

extern AMediaDataSource* AMediaDataSource_new(void);
extern void AMediaDataSource_delete(AMediaDataSource*);
extern void AMediaDataSource_setUserdata(AMediaDataSource*, void*);
extern void AMediaDataSource_setReadAt(AMediaDataSource*, long (*)(void*, int64_t, void*, size_t));
extern void AMediaDataSource_setGetSize(AMediaDataSource*, long (*)(void*));
extern AMediaMuxer* AMediaMuxer_new(int, int);

extern int __android_log_print(int, const char*, const char*, ...);
extern int close(int);
extern void* memcpy(void*, const void*, size_t);
extern int strncmp(const char*, const char*, size_t);
typedef struct { int32_t state[10]; } pthread_mutex_t;
typedef struct { int32_t state[12]; } pthread_cond_t;
extern int pthread_create(long*, const void*, void* (*)(void*), void*);
extern int pthread_mutex_lock(pthread_mutex_t*);
extern int pthread_mutex_unlock(pthread_mutex_t*);
extern int pthread_cond_wait(pthread_cond_t*, pthread_mutex_t*);
extern int pthread_cond_signal(pthread_cond_t*);
extern long pthread_self(void);

#define LOG(...) __android_log_print(4, "native-media", __VA_ARGS__)

static uint32_t crc32(const uint8_t* data, size_t size) {
  uint32_t crc = 0xFFFFFFFFu;
  for (size_t i = 0; i < size; ++i) {
    crc ^= data[i];
    for (int k = 0; k < 8; ++k) crc = (crc >> 1) ^ (0xEDB88320u & (0u - (crc & 1)));
  }
  return ~crc;
}

// The extractor on the asset's range of the APK, with the track of that kind selected.
static AMediaExtractor* open_track(AAssetManager* assets, const char* file, const char* kind, AMediaFormat** format) {
  AAsset* asset = AAssetManager_open(assets, file, 0);
  long start = 0, length = 0;
  int fd = AAsset_openFileDescriptor(asset, &start, &length);
  AAsset_close(asset);
  AMediaExtractor* ex = AMediaExtractor_new();
  media_status_t status = AMediaExtractor_setDataSourceFd(ex, fd, start, length);
  close(fd);  // the extractor has its own
  if (status != 0) LOG("setDataSourceFd : %d", status);
  size_t tracks = AMediaExtractor_getTrackCount(ex);
  for (size_t i = 0; i < tracks; ++i) {
    AMediaFormat* f = AMediaExtractor_getTrackFormat(ex, i);
    const char* mime = "";
    if (AMediaFormat_getString(f, AMEDIAFORMAT_KEY_MIME, &mime) && strncmp(mime, kind, 6) == 0) {
      AMediaExtractor_selectTrack(ex, i);
      LOG("piste %d sur %d, plage de l'APK %d : %s", (int)i, (int)tracks, start > 0, AMediaFormat_toString(f));
      *format = f;
      return ex;
    }
    AMediaFormat_delete(f);
  }
  AMediaExtractor_delete(ex);
  return NULL;
}

// The next sample into an input buffer of the codec, or the end of the stream.
static void feed(AMediaExtractor* ex, AMediaCodec* codec, size_t index, int* ended) {
  size_t capacity = 0;
  uint8_t* buffer = AMediaCodec_getInputBuffer(codec, index, &capacity);
  long size = AMediaExtractor_readSampleData(ex, buffer, capacity);
  int64_t time = AMediaExtractor_getSampleTime(ex);
  if (size < 0) {
    *ended = 1;
    size = time = 0;
  }
  AMediaCodec_queueInputBuffer(codec, index, 0, (size_t)size, (uint64_t)time, *ended ? FLAG_END_OF_STREAM : 0);
  AMediaExtractor_advance(ex);
}

static void pictures(AAssetManager* assets, const char* file) {
  AMediaFormat* format = NULL;
  AMediaExtractor* ex = open_track(assets, file, "video/", &format);
  const char* mime = "";
  AMediaFormat_getString(format, AMEDIAFORMAT_KEY_MIME, &mime);
  AMediaCodec* codec = AMediaCodec_createDecoderByType(mime);
  if (!codec) {
    LOG("[SKIP] pas de décodeur %s (H.264 : Media Foundation)", mime);
    return;
  }
  char* name = NULL;
  AMediaCodec_getName(codec, &name);
  int32_t as_string = 0;
  int64_t duration = 0;
  void* csd = NULL;
  size_t csd_size = 0;
  _Bool typed = !AMediaFormat_getInt32(format, AMEDIAFORMAT_KEY_MIME, &as_string) &&
                AMediaFormat_getInt64(format, AMEDIAFORMAT_KEY_DURATION, &duration) &&
                AMediaFormat_getBuffer(format, AMEDIAFORMAT_KEY_CSD_0, &csd, &csd_size);
  LOG("codec %s, durée %d ms, csd-0 de %d octets, types respectés %d", name, (int)(duration / 1000), (int)csd_size, typed);
  AMediaCodec_releaseName(codec, name);
  media_status_t configured = AMediaCodec_configure(codec, format, NULL, NULL, 0);
  media_status_t started = AMediaCodec_start(codec);
  int fed_all = 0, count = 0, formats = 0;
  uint32_t first = 0;
  int64_t last = -1;
  for (;;) {
    if (!fed_all) {
      long in = AMediaCodec_dequeueInputBuffer(codec, 2000);
      if (in >= 0) feed(ex, codec, (size_t)in, &fed_all);
    }
    AMediaCodecBufferInfo info;
    long out = AMediaCodec_dequeueOutputBuffer(codec, &info, 2000);
    if (out == TRY_AGAIN_LATER) continue;
    if (out == OUTPUT_FORMAT_CHANGED) {
      AMediaFormat* f = AMediaCodec_getOutputFormat(codec);
      if (formats++ == 0) LOG("images : %s", AMediaFormat_toString(f));
      AMediaFormat_delete(f);
      continue;
    }
    if (out < 0) {
      LOG("dequeueOutputBuffer : %d", (int)out);
      break;
    }
    if (info.size > 0) {
      size_t size = 0;
      const uint8_t* data = AMediaCodec_getOutputBuffer(codec, (size_t)out, &size);
      if (count++ == 0) first = crc32(data, size);
      last = info.presentationTimeUs;
    }
    AMediaCodec_releaseOutputBuffer(codec, (size_t)out, 0);
    if (info.flags & FLAG_END_OF_STREAM) break;
  }
  media_status_t stopped = AMediaCodec_stop(codec);
  LOG("%d images, dernière à %d us, CRC-32 de la première %08x ; configure %d, start %d, stop %d", count, (int)last, first,
      configured, started, stopped);
  AMediaCodec_delete(codec);
  AMediaFormat_delete(format);
  AMediaExtractor_delete(ex);
}

// The sound, decoded by the callbacks of an asynchronous codec.
struct sound {
  AMediaExtractor* extractor;
  pthread_mutex_t lock;
  pthread_cond_t done;
  int fed_all, finished, formats, buffers, samples, crossings, errors;
  int16_t previous;
  long thread;
};

static void sound_input(AMediaCodec* codec, void* data, int32_t index) {
  struct sound* s = data;
  s->thread = pthread_self();
  if (!s->fed_all) feed(s->extractor, codec, (size_t)index, &s->fed_all);
}
static void sound_output(AMediaCodec* codec, void* data, int32_t index, AMediaCodecBufferInfo* info) {
  struct sound* s = data;
  size_t size = 0;
  const int16_t* pcm = (const int16_t*)AMediaCodec_getOutputBuffer(codec, (size_t)index, &size);
  for (int i = 0; i < info->size / 2; ++i, ++s->samples) {
    // The steady part of the tone, away from the encoder's delay and end.
    if (s->samples > 2048 && s->samples <= 8192 && (s->previous < 0) != (pcm[i] < 0)) s->crossings++;
    s->previous = pcm[i];
  }
  if (info->size > 0) s->buffers++;
  AMediaCodec_releaseOutputBuffer(codec, (size_t)index, 0);
  if (info->flags & FLAG_END_OF_STREAM) {
    pthread_mutex_lock(&s->lock);
    s->finished = 1;
    pthread_cond_signal(&s->done);
    pthread_mutex_unlock(&s->lock);
  }
}
static void sound_format(AMediaCodec* codec, void* data, AMediaFormat* format) {
  struct sound* s = data;
  if (s->formats++ == 0) LOG("son : %s", AMediaFormat_toString(format));
  AMediaFormat_delete(format);
}
static void sound_error(AMediaCodec* codec, void* data, media_status_t error, int32_t action, const char* detail) {
  struct sound* s = data;
  s->errors++;
  LOG("erreur asynchrone %d (%d) : %s", error, action, detail);
  pthread_mutex_lock(&s->lock);
  s->finished = 1;
  pthread_cond_signal(&s->done);
  pthread_mutex_unlock(&s->lock);
}

static void sounds(AAssetManager* assets) {
  static struct sound s;
  AMediaFormat* format = NULL;
  s.extractor = open_track(assets, "clip.mp4", "audio/", &format);
  AMediaCodec* codec = AMediaCodec_createDecoderByType("audio/mp4a-latm");
  if (!codec) {
    LOG("[SKIP] pas de décodeur AAC (Media Foundation)");
    return;
  }
  AMediaCodecOnAsyncNotifyCallback callbacks = {sound_input, sound_output, sound_format, sound_error};
  media_status_t set = AMediaCodec_setAsyncNotifyCallback(codec, callbacks, &s);
  media_status_t configured = AMediaCodec_configure(codec, format, NULL, NULL, 0);
  media_status_t started = AMediaCodec_start(codec);
  long refused = AMediaCodec_dequeueInputBuffer(codec, 0);  // not in this mode
  pthread_mutex_lock(&s.lock);
  while (!s.finished) pthread_cond_wait(&s.done, &s.lock);
  pthread_mutex_unlock(&s.lock);
  media_status_t stopped = AMediaCodec_stop(codec);
  LOG("%d tampons, %d échantillons, %d passages par zéro en 6144, erreurs %d, autre fil %d ; appel synchrone %d, états %d %d %d %d",
      s.buffers, s.samples, s.crossings, s.errors, s.thread != pthread_self(), (int)refused, set, configured, started, stopped);
  AMediaCodec_delete(codec);
  AMediaFormat_delete(format);
  AMediaExtractor_delete(s.extractor);
}

struct memory {
  const uint8_t* bytes;
  long size;
  int reads;
};
static long memory_read(void* data, int64_t offset, void* buffer, size_t size) {
  struct memory* m = data;
  m->reads++;
  if (offset >= m->size) return -1;
  size_t left = (size_t)(m->size - offset);
  if (size > left) size = left;
  memcpy(buffer, m->bytes + offset, size);
  return (long)size;
}
static long memory_size(void* data) { return ((struct memory*)data)->size; }

static void others(AAssetManager* assets) {
  AAsset* asset = AAssetManager_open(assets, "clip.mp4", 0);
  struct memory m = {AAsset_getBuffer(asset), AAsset_getLength(asset), 0};
  AMediaDataSource* source = AMediaDataSource_new();
  AMediaDataSource_setUserdata(source, &m);
  AMediaDataSource_setReadAt(source, memory_read);
  AMediaDataSource_setGetSize(source, memory_size);
  AMediaExtractor* ex = AMediaExtractor_new();
  media_status_t opened = AMediaExtractor_setDataSourceCustom(ex, source);
  AMediaExtractor_selectTrack(ex, 0);
  uint8_t sample[4096];
  int count = 0;
  long bytes = 0;
  do {
    long n = AMediaExtractor_readSampleData(ex, sample, sizeof sample);
    if (n < 0) break;
    bytes += n;
    count++;
  } while (AMediaExtractor_advance(ex));
  long end = AMediaExtractor_readSampleData(ex, sample, sizeof sample);
  int64_t end_time = AMediaExtractor_getSampleTime(ex);
  media_status_t back = AMediaExtractor_seekTo(ex, 0, 0);
  LOG("source de l'application : %d, lue %d ; %d images, %d octets ; à la fin %d et %d ; retour %d : temps %d, clé %d", opened,
      m.reads > 0, count, (int)bytes, (int)end, (int)end_time, back, (int)AMediaExtractor_getSampleTime(ex),
      (int)AMediaExtractor_getSampleFlags(ex));
  AMediaExtractor_delete(ex);
  AMediaDataSource_delete(source);
  AAsset_close(asset);

  AMediaFormat* f = AMediaFormat_new();
  AMediaFormat_setString(f, AMEDIAFORMAT_KEY_MIME, "video/x-inconnu");
  AMediaFormat_setFloat(f, "frame-rate", 29.97f);
  int32_t rate = -7;
  _Bool as_int = AMediaFormat_getInt32(f, "frame-rate", &rate);
  LOG("format : %s ; entier %d (%d)", AMediaFormat_toString(f), as_int, rate);
  AMediaFormat_delete(f);
  LOG("encodeur %d, codec inconnu %d, multiplexeur %d", AMediaCodec_createEncoderByType("video/x-vnd.on2.vp9") != NULL,
      AMediaCodec_createDecoderByType("video/x-inconnu") != NULL, AMediaMuxer_new(-1, 0) != NULL);
}

// The codec's next output, into `out` from `*used` on; whether the end has come. Its presentation time tells the
// frames before it, of `frame` bytes and 20 ms.
static int amr_drain(AMediaCodec* codec, uint8_t* out, size_t capacity, size_t* used, size_t frame, int* steady) {
  AMediaCodecBufferInfo info;
  long index = AMediaCodec_dequeueOutputBuffer(codec, &info, 2000);
  if (index < 0) return index != TRY_AGAIN_LATER && index != OUTPUT_FORMAT_CHANGED;
  size_t size = 0;
  const uint8_t* data = AMediaCodec_getOutputBuffer(codec, (size_t)index, &size);
  if (info.size > 0 && *used + (size_t)info.size <= capacity) {
    if (info.presentationTimeUs != (int64_t)(*used / frame) * 20000) *steady = 0;
    memcpy(out + *used, data + info.offset, (size_t)info.size);
    *used += (size_t)info.size;
  }
  AMediaCodec_releaseOutputBuffer(codec, (size_t)index, 0);
  return (info.flags & FLAG_END_OF_STREAM) != 0;
}

// `in`, a chunk at a time, through a codec of AMR NB; `status` tells what configure, start and stop answer.
static size_t amr_pass(AMediaCodec* codec, uint32_t flags, const uint8_t* in, size_t length, size_t chunk, size_t frame_in, uint8_t* out,
                       size_t capacity, size_t frame_out, int* status, int* steady) {
  AMediaFormat* format = AMediaFormat_new();
  AMediaFormat_setString(format, AMEDIAFORMAT_KEY_MIME, "audio/3gpp");
  AMediaFormat_setInt32(format, "sample-rate", 8000);
  AMediaFormat_setInt32(format, "channel-count", 1);
  AMediaFormat_setInt32(format, "bitrate", 12200);
  status[0] = AMediaCodec_configure(codec, format, NULL, NULL, flags);
  status[1] = AMediaCodec_start(codec);
  AMediaFormat_delete(format);
  size_t used = 0, fed = 0;
  int ended = 0;
  if (status[0] == 0 && status[1] == 0) {
    while (!amr_drain(codec, out, capacity, &used, frame_out, steady)) {
      if (ended) continue;
      long index = AMediaCodec_dequeueInputBuffer(codec, 0);
      if (index < 0) continue;
      size_t room = 0;
      uint8_t* buffer = AMediaCodec_getInputBuffer(codec, (size_t)index, &room);
      size_t size = length - fed < chunk ? length - fed : chunk;
      memcpy(buffer, in + fed, size);
      ended = size == 0;
      AMediaCodec_queueInputBuffer(codec, (size_t)index, 0, size, fed / frame_in * 20000, ended ? FLAG_END_OF_STREAM : 0);
      fed += size;
    }
  }
  status[2] = AMediaCodec_stop(codec);
  return used;
}

static void amr(void) {
  static int16_t tone[8000], back[8000 + 160];
  static uint8_t coded[4096];
  // A sine of 440 Hz by the recurrence of its samples: 2 cos(2 pi 440 / 8000).
  double before = 0, now = 8192 * 0.33873792024529137;
  for (int i = 0; i < 8000; ++i) {
    tone[i] = (int16_t)before;
    double next = 1.8817615379084509 * now - before;
    before = now;
    now = next;
  }
  AMediaCodec* encoder = AMediaCodec_createEncoderByType("audio/3gpp");
  AMediaCodec* decoder = AMediaCodec_createDecoderByType("audio/3gpp");
  if (!encoder || !decoder) {
    LOG("AMR : encodeur %d, décodeur %d", encoder != NULL, decoder != NULL);
    return;
  }
  char *encoder_name = NULL, *decoder_name = NULL;
  AMediaCodec_getName(encoder, &encoder_name);
  AMediaCodec_getName(decoder, &decoder_name);
  int in[3], out[3], steady = 1;
  size_t bytes = amr_pass(encoder, 1 /* CONFIGURE_FLAG_ENCODE */, (const uint8_t*)tone, sizeof tone, 640, 320, coded, sizeof coded, 32, in, &steady);
  size_t pcm = amr_pass(decoder, 0, coded, bytes, 32, 32, (uint8_t*)back, sizeof back, 320, out, &steady) / 2;
  int crossings = 0;
  for (size_t i = 1024; i < 1024 + 6144 && i < pcm; ++i) crossings += (back[i - 1] < 0) != (back[i] < 0);
  LOG("AMR : %s, états %d %d %d, %d trames, %d octets, type %d, temps réguliers %d ; %s, états %d %d %d, %d échantillons, %d passages par zéro en 6144 ; "
      "encodeur AMR WB %d",
      encoder_name, in[0], in[1], in[2], (int)(bytes / 32), (int)bytes, coded[0] >> 3 & 15, steady, decoder_name, out[0], out[1], out[2], (int)pcm,
      crossings, AMediaCodec_createEncoderByType("audio/amr-wb") != NULL);
  AMediaCodec_releaseName(encoder, encoder_name);
  AMediaCodec_releaseName(decoder, decoder_name);
  AMediaCodec_delete(encoder);
  AMediaCodec_delete(decoder);
}

static void* run(void* data) {
  ANativeActivity* activity = data;
  pictures(activity->assetManager, "clip.mp4");
  sounds(activity->assetManager);
  others(activity->assetManager);
  pictures(activity->assetManager, "vp8.webm");
  pictures(activity->assetManager, "vp9.mp4");
  pictures(activity->assetManager, "av1.mp4");
  pictures(activity->assetManager, "hevc.mp4");
  pictures(activity->assetManager, "mpeg4.mp4");
  pictures(activity->assetManager, "h263.3gp");
  amr();
  LOG("fin");
  ANativeActivity_finish(activity);
  return NULL;
}

__attribute__((visibility("default"))) void ANativeActivity_onCreate(ANativeActivity* activity, void* state, size_t size) {
  long thread;
  pthread_create(&thread, NULL, run, activity);
}
