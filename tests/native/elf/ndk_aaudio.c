// AAudio as an application's library uses it (test_native_audio.cpp), on x86_64 and on arm64: the API is
// declared here from aaudio/AAudio.h (frameworks/av/media/libaaudio, android-17.0.0_r1). Each function
// returns 0, or the line of the first check that failed; what was really heard is the test's to look at.
#include <stddef.h>
#include <stdint.h>

#define CHECK(c) do { if (!(c)) return __LINE__; } while (0)
#define GET(v) __atomic_load_n(&(v), __ATOMIC_SEQ_CST)
#define SET(v, x) __atomic_store_n(&(v), x, __ATOMIC_SEQ_CST)
#define WAIT(c) do { int left = 5000; while (!(c) && --left) usleep(2000); CHECK(c); } while (0)

extern int usleep(unsigned);
extern long pthread_self(void);
extern int pthread_create(long*, const void*, void* (*)(void*), void*);
extern int pthread_join(long, void**);
extern void* memset(void*, int, size_t);
extern int strcmp(const char*, const char*);
struct timespec { int64_t tv_sec, tv_nsec; };
extern int clock_gettime(int, struct timespec*);

typedef struct Builder Builder;
typedef struct Stream Stream;
typedef int32_t DataCallback(Stream*, void*, void*, int32_t);
typedef void ErrorCallback(Stream*, void*, int32_t);
struct Playback { int32_t fallback, stretch; float pitch, speed; };
#define B(name) AAudioStreamBuilder_##name
#define S(name) AAudioStream_##name
extern const char *AAudio_convertResultToText(int32_t), *AAudio_convertStreamStateToText(int32_t);
extern int32_t AAudio_createStreamBuilder(Builder**), AAudio_getMMapPolicy(void), AAudio_setMMapPolicy(int32_t),
    AAudio_getPlatformMMapPolicy(int32_t, int32_t), AAudio_getPlatformMMapExclusivePolicy(int32_t, int32_t),
    AAudio_getFlushFromFrameSupport(const Builder*);
extern void B(setPerformanceMode)(Builder*, int32_t), B(setDeviceId)(Builder*, int32_t), B(setSampleRate)(Builder*, int32_t),
    B(setSamplesPerFrame)(Builder*, int32_t), B(setChannelCount)(Builder*, int32_t), B(setChannelMask)(Builder*, uint32_t),
    B(setFormat)(Builder*, int32_t), B(setSharingMode)(Builder*, int32_t), B(setDirection)(Builder*, int32_t),
    B(setBufferCapacityInFrames)(Builder*, int32_t), B(setUsage)(Builder*, int32_t), B(setContentType)(Builder*, int32_t),
    B(setInputPreset)(Builder*, int32_t), B(setAllowedCapturePolicy)(Builder*, int32_t), B(setSessionId)(Builder*, int32_t),
    B(setSpatializationBehavior)(Builder*, int32_t), B(setFramesPerDataCallback)(Builder*, int32_t),
    B(setPrivacySensitive)(Builder*, _Bool), B(setIsContentSpatialized)(Builder*, _Bool), B(setPackageName)(Builder*, const char*),
    B(setAttributionTag)(Builder*, const char*), B(setDataCallback)(Builder*, DataCallback*, void*),
    B(setErrorCallback)(Builder*, ErrorCallback*, void*), B(clearTags)(Builder*);
extern int32_t B(setPartialDataCallback)(Builder*, DataCallback*, void*), B(addTag)(Builder*, const char*),
    B(openStream)(Builder*, Stream**), B(delete)(Builder*);
extern int32_t S(close)(Stream*), S(release)(Stream*), S(requestStart)(Stream*), S(requestPause)(Stream*), S(requestFlush)(Stream*),
    S(requestStop)(Stream*), S(getState)(Stream*), S(waitForStateChange)(Stream*, int32_t, int32_t*, int64_t),
    S(read)(Stream*, void*, int32_t, int64_t), S(write)(Stream*, const void*, int32_t, int64_t), S(setBufferSizeInFrames)(Stream*, int32_t),
    S(getBufferSizeInFrames)(Stream*), S(getFramesPerDataCallback)(Stream*), S(getFramesPerBurst)(Stream*),
    S(getBufferCapacityInFrames)(Stream*), S(getXRunCount)(Stream*), S(getSampleRate)(Stream*), S(getSamplesPerFrame)(Stream*),
    S(getChannelCount)(Stream*), S(getPerformanceMode)(Stream*), S(getDeviceId)(Stream*), S(getDeviceIds)(Stream*, int32_t*, int32_t*),
    S(getFormat)(Stream*), S(getSharingMode)(Stream*), S(getDirection)(Stream*), S(getUsage)(Stream*), S(getContentType)(Stream*),
    S(getInputPreset)(Stream*), S(getAllowedCapturePolicy)(Stream*), S(getSpatializationBehavior)(Stream*), S(getSessionId)(Stream*),
    S(getTimestamp)(Stream*, int32_t, int64_t*, int64_t*), S(getHardwareChannelCount)(Stream*), S(getHardwareSampleRate)(Stream*),
    S(getHardwareFormat)(Stream*), S(setOffloadDelayPadding)(Stream*, int32_t, int32_t), S(getOffloadDelay)(Stream*),
    S(getOffloadPadding)(Stream*), S(setOffloadEndOfStream)(Stream*), S(flushFromFrame)(Stream*, int32_t, int64_t*),
    S(setPlaybackParameters)(Stream*, const struct Playback*), S(getPlaybackParameters)(Stream*, struct Playback*),
    S(obtainTags)(Stream*, char***);
extern void S(destroyTags)(Stream*, char**);
extern uint32_t S(getChannelMask)(Stream*);
extern int64_t S(getFramesWritten)(Stream*), S(getFramesRead)(Stream*);
extern _Bool S(isMMapUsed)(Stream*), S(isPrivacySensitive)(Stream*), S(isContentSpatialized)(Stream*);

enum { ILLEGAL = -898, INTERNAL = -896, INVALID_STATE = -895, UNIMPLEMENTED = -890, NULL_ = -886, TIMEOUT = -885, INVALID_FORMAT = -883,
       OUT_OF_RANGE = -882, NO_SERVICE = -881, INVALID_RATE = -880 };
enum { OPEN = 2, STARTING, STARTED, PAUSING, PAUSED, FLUSHING, FLUSHED, STOPPING, STOPPED };
enum { INPUT = 1, DISCONNECTED_STATE = 13, DISCONNECTED = -899 };
enum { I16 = 1, FLOAT = 2, I24 = 3, I32 = 4, NONE = 10, POWER_SAVING = 11, LOW_LATENCY = 12, OFFLOADED = 13 };
#define SECOND 1000000000ll

// 440 Hz at half the scale, a sample at a time: x(n+1) = 2 cos(w) x(n) - x(n-1).
struct Sine { double x, before, twice_cos; };
static void sine_start(struct Sine* s, int rate) {
  const double w = 2 * 3.14159265358979323846 * 440 / rate, w2 = w * w;
  const double sine = w * (1 - w2 / 6 * (1 - w2 / 20 * (1 - w2 / 42 * (1 - w2 / 72))));
  s->twice_cos = 2 * (1 - w2 / 2 * (1 - w2 / 12 * (1 - w2 / 30 * (1 - w2 / 56 * (1 - w2 / 90)))));
  s->x = 0;
  s->before = -0.5 * sine;
}
static uint8_t* sine_fill(struct Sine* s, uint8_t* out, int frames, int channels, int format) {
  const int bytes = format == I16 ? 2 : format == I24 ? 3 : 4;
  for (int i = 0; i < frames; i++) {
    const double x = s->x;
    s->x = s->twice_cos * x - s->before;
    s->before = x;
    union { float f; int32_t i; } v;
    if (format == FLOAT) v.f = (float)x;
    else v.i = (int32_t)(x * (double)((1ll << (bytes * 8 - 1)) - 1));
    for (int c = 0; c < channels; c++) {
      for (int b = 0; b < bytes; b++) *out++ = (uint8_t)(v.i >> (8 * b));
    }
  }
  return out;
}

static int wait_state(Stream* s, int32_t passing, int32_t wanted) {
  int32_t state = S(getState)(s);
  for (int i = 0; i < 100 && state == passing; i++) S(waitForStateChange)(s, passing, &state, SECOND / 10);
  return state == wanted;
}

// --- By write -------------------------------------------------------------------------------------

static uint8_t samples[48000 * 4 * 2];

int tone_by_write(int rate, int channels, int format, int frames) {
  Builder* b;
  Stream* s;
  struct Sine sine;
  CHECK(AAudio_createStreamBuilder(&b) == 0);
  B(setSampleRate)(b, rate);
  B(setChannelCount)(b, channels);
  B(setFormat)(b, format);
  CHECK(B(openStream)(b, &s) == 0 && B(delete)(b) == 0);
  CHECK(S(getSampleRate)(s) == rate && S(getChannelCount)(s) == channels && S(getFormat)(s) == format);
  CHECK(S(requestStart)(s) == 0);
  sine_start(&sine, rate);
  for (int left = frames; left > 0;) {
    const int n = left < 700 ? left : 700;
    sine_fill(&sine, samples, n, channels, format);
    CHECK(S(write)(s, samples, n, SECOND) == n);
    left -= n;
  }
  CHECK(S(getFramesWritten)(s) == frames);
  WAIT(S(getFramesRead)(s) > 0);
  CHECK(S(requestStop)(s) == 0 && wait_state(s, STOPPING, STOPPED));
  CHECK(S(getFramesRead)(s) == frames);
  usleep(200000);  // the end of the track's buffer
  CHECK(S(close)(s) == 0);
  return 0;
}

// --- By callback ----------------------------------------------------------------------------------

struct Player {
  struct Sine sine;
  int left, channels, format, calls, other_thread, wrong_size, expected, stopped, partial;
  long thread;
  Stream *stream, *other;
  int results[8];
};

static int32_t give(Stream* s, void* context, void* audio, int32_t frames) {
  struct Player* p = context;
  SET(p->calls, p->calls + 1);
  if (pthread_self() != p->thread) p->other_thread = 1;
  if (p->expected && frames != p->expected) p->wrong_size = frames;
  if (p->left <= 0) {
    memset(audio, 0x55, (size_t)frames * p->channels * (p->format == I16 ? 2 : 4));  // never heard
    SET(p->stopped, 1);
    return 1;  // STOP
  }
  sine_fill(&p->sine, audio, frames, p->channels, p->format);
  p->left -= frames;
  return 0;
}
// 100 frames at most, nothing one time out of five.
static int32_t give_some(Stream* s, void* context, void* audio, int32_t frames) {
  struct Player* p = context;
  SET(p->calls, p->calls + 1);
  if (p->left <= 0) {
    SET(p->stopped, 1);
    return -1;
  }
  int n = p->calls % 5 == 0 ? 0 : frames < 100 ? frames : 100;
  if (n > p->left) n = p->left;
  sine_fill(&p->sine, audio, n, p->channels, p->format);
  p->left -= n;
  return n;
}

static struct Player player;
static int start_player(struct Player* p, Builder* b, int channels, int format, int frames, DataCallback* callback) {
  memset(p, 0, sizeof *p);
  p->channels = channels;
  p->format = format;
  p->left = frames;
  p->thread = pthread_self();
  sine_start(&p->sine, 48000);
  B(setSampleRate)(b, 48000);
  B(setChannelCount)(b, channels);
  B(setFormat)(b, format);
  if (callback == give_some) CHECK(B(setPartialDataCallback)(b, callback, p) == 0);
  else B(setDataCallback)(b, callback, p);
  CHECK(B(openStream)(b, &p->stream) == 0);
  return 0;
}

// per_callback: setFramesPerDataCallback, 0 for none; partial: the callback of API 37.
int tone_by_callback(int channels, int format, int performance, int per_callback, int partial, int frames) {
  struct Player* p = &player;
  Builder* b;
  CHECK(AAudio_createStreamBuilder(&b) == 0);
  B(setPerformanceMode)(b, performance);
  if (per_callback) B(setFramesPerDataCallback)(b, per_callback);
  int failed = start_player(p, b, channels, format, frames, partial ? give_some : give);
  if (failed) return failed;
  CHECK(B(delete)(b) == 0);
  p->expected = partial ? 0 : per_callback ? per_callback : 0;
  Stream* s = p->stream;
  CHECK(S(getPerformanceMode)(s) == (performance == LOW_LATENCY && channels <= 2 ? LOW_LATENCY : NONE));
  CHECK(S(getFramesPerDataCallback)(s) == per_callback);
  usleep(30000);
  CHECK(GET(p->calls) == 0);
  CHECK(S(requestStart)(s) == 0);
  int32_t state = STARTING;
  CHECK(S(waitForStateChange)(s, STARTING, &state, 5 * SECOND) == 0 && state == STARTED);
  CHECK(S(write)(s, samples, 10, 0) == INVALID_STATE);
  WAIT(GET(p->stopped));
  CHECK(wait_state(s, STARTED, STOPPING) || S(getState)(s) == STOPPED);
  CHECK(wait_state(s, STOPPING, STOPPED));
  const int calls = GET(p->calls);
  CHECK(S(getFramesWritten)(s) == S(getFramesRead)(s) && S(getFramesWritten)(s) >= frames);
  usleep(200000);
  CHECK(GET(p->calls) == calls && p->other_thread == !partial && p->wrong_size == 0);
  CHECK(S(close)(s) == 0);
  return 0;
}

// --- States ---------------------------------------------------------------------------------------

int states(void) {
  Builder* b;
  Stream* s;
  int32_t state = 0;
  int64_t frame, time, frame2, time2;
  struct timespec now;
  CHECK(AAudio_createStreamBuilder(&b) == 0);
  B(setFormat)(b, I16);
  B(setChannelCount)(b, 1);
  CHECK(B(openStream)(b, &s) == 0 && B(delete)(b) == 0);
  memset(samples, 0, sizeof samples);
  const int capacity = S(getBufferCapacityInFrames)(s), burst = S(getFramesPerBurst)(s);
  CHECK(burst == 480 && capacity == 1920 && S(getBufferSizeInFrames)(s) == capacity);
  CHECK(S(getState)(s) == OPEN && S(getFramesRead)(s) == 0 && S(getFramesWritten)(s) == 0);
  CHECK(S(waitForStateChange)(s, OPEN, &state, SECOND / 50) == TIMEOUT && state == OPEN);
  CHECK(S(waitForStateChange)(s, OPEN, NULL, 0) == TIMEOUT);
  CHECK(S(waitForStateChange)(s, STARTED, &state, SECOND) == 0 && state == OPEN);
  CHECK(S(getTimestamp)(s, 1, &frame, &time) == INVALID_STATE);

  // Before the start a write takes what the buffer holds; its size is what may be set.
  CHECK(S(setBufferSizeInFrames)(s, 1) == burst && S(getBufferSizeInFrames)(s) == burst);
  CHECK(S(write)(s, samples, 5000, 0) == burst && S(write)(s, samples, 5000, 0) == 0);
  CHECK(S(setBufferSizeInFrames)(s, 1 << 30) == capacity);
  CHECK(S(write)(s, samples, 5000, SECOND) == capacity - burst);
  CHECK(S(getFramesWritten)(s) == capacity);

  CHECK(S(requestStart)(s) == 0 && S(requestStart)(s) == INVALID_STATE);
  CHECK(S(requestFlush)(s) == INVALID_STATE);
  CHECK(wait_state(s, STARTING, STARTED));
  CHECK(S(requestStart)(s) == INVALID_STATE);
  CHECK(S(write)(s, samples, 9600, SECOND) == 9600);  // 200 ms, played but for the buffer
  // No timestamp once all was played, which happens when this thread waits for a processor.
  int more = 0;
  while (S(getTimestamp)(s, 1, &frame, &time) != 0 || S(getTimestamp)(s, 7, &frame2, &time2) != 0) {
    CHECK(++more < 100 && S(write)(s, samples, 480, SECOND) == 480);
  }
  more = 9600 + 480 * more;
  CHECK(frame >= 9600 && frame < more + capacity && frame2 >= frame && time2 >= time);
  CHECK(clock_gettime(1, &now) == 0);
  const int64_t late = now.tv_sec * SECOND + now.tv_nsec - time2;
  CHECK(late >= 0 && late < SECOND / 2);
  CHECK(S(getTimestamp)(s, 0, &frame, &time) == ILLEGAL && S(getTimestamp)(s, 1, NULL, &time) == NULL_);

  // A pause keeps what was not played, a flush drops it and counts it as read.
  CHECK(S(requestPause)(s) == 0 && wait_state(s, PAUSING, PAUSED) && S(requestPause)(s) == 0);
  const int64_t read = S(getFramesRead)(s), written = S(getFramesWritten)(s);
  CHECK(written == more + capacity && read >= 9600 && read <= written);
  usleep(50000);
  CHECK(S(getFramesRead)(s) == read);
  CHECK(S(requestStart)(s) == 0 && wait_state(s, STARTING, STARTED));
  WAIT(S(getFramesRead)(s) == written);
  WAIT(S(getXRunCount)(s) > 0);
  CHECK(S(write)(s, samples, 1000, SECOND) == 1000);
  CHECK(S(requestPause)(s) == 0 && wait_state(s, PAUSING, PAUSED));
  CHECK(S(requestFlush)(s) == 0 && wait_state(s, FLUSHING, FLUSHED));
  CHECK(S(getFramesRead)(s) == written + 1000 && S(getFramesWritten)(s) == written + 1000);
  CHECK(S(requestFlush)(s) == 0 && wait_state(s, FLUSHING, FLUSHED));

  // The counts go on after a stop and a new start.
  CHECK(S(requestStart)(s) == 0 && S(write)(s, samples, 4800, SECOND) == 4800);
  CHECK(S(requestStop)(s) == 0 && S(requestStop)(s) == 0 && wait_state(s, STOPPING, STOPPED));
  CHECK(S(getFramesRead)(s) == written + 5800);
  CHECK(S(requestPause)(s) == 0 && S(getState)(s) == PAUSED && S(requestStop)(s) == 0 && S(getState)(s) == STOPPED);
  usleep(100000);
  CHECK(S(requestStart)(s) == 0 && S(write)(s, samples, 4800, SECOND) == 4800);
  const int64_t again = S(getFramesRead)(s);
  CHECK(again > written + 5800 && again <= written + 10600);

  CHECK(S(release)(s) == 0 && S(getState)(s) == 11 /* CLOSING */ && S(release)(s) == 0);
  CHECK(S(requestStart)(s) == INVALID_STATE && S(requestPause)(s) == INVALID_STATE && S(requestStop)(s) == INVALID_STATE);
  CHECK(S(close)(s) == 0 && S(close)(NULL) == NULL_ && S(release)(NULL) == NULL_);
  return 0;
}

// --- What a stream gets, and what is refused ------------------------------------------------------

int values(void) {
  Builder* b;
  Stream* s;
  int32_t ids[4], count = 4;
  struct Playback play;
  char** tags;
  CHECK(AAudio_createStreamBuilder(&b) == 0);
  B(setSharingMode)(b, 0 /* EXCLUSIVE */);
  B(setPerformanceMode)(b, LOW_LATENCY);  // without a callback: not granted
  B(setPackageName)(b, "a.b");
  B(setAttributionTag)(b, NULL);
  B(setIsContentSpatialized)(b, 1);
  B(setInputPreset)(b, 7 /* VOICE_COMMUNICATION */);
  CHECK(B(openStream)(b, &s) == 0);
  CHECK(S(getSampleRate)(s) == 48000 && S(getSamplesPerFrame)(s) == 2 && S(getFormat)(s) == FLOAT && S(getChannelMask)(s) == 3);
  CHECK(S(getSharingMode)(s) == 1 && S(getPerformanceMode)(s) == NONE && S(getDirection)(s) == 0);
  CHECK(S(getUsage)(s) == 1 && S(getContentType)(s) == 2 && S(getInputPreset)(s) == 7 && S(getAllowedCapturePolicy)(s) == 1);
  CHECK(S(getSpatializationBehavior)(s) == 1 && S(isContentSpatialized)(s) && S(isPrivacySensitive)(s) && !S(isMMapUsed)(s));
  CHECK(S(getSessionId)(s) == -1 && S(getDeviceId)(s) == 0 && S(getDeviceIds)(s, ids, &count) == 0);
  CHECK(S(getDeviceIds)(s, ids, NULL) == ILLEGAL);
  CHECK(S(getHardwareSampleRate)(s) == 48000 && S(getHardwareChannelCount)(s) == 2 && S(getHardwareFormat)(s) == I16);
  CHECK(S(getXRunCount)(s) == 0 && S(getFramesPerDataCallback)(s) == 0);
  CHECK(S(obtainTags)(s, &tags) == 0 && tags == NULL);
  CHECK(S(setOffloadDelayPadding)(s, -1, 0) == ILLEGAL && S(setOffloadDelayPadding)(s, 1, 1) == UNIMPLEMENTED);
  CHECK(S(getOffloadDelay)(s) == UNIMPLEMENTED && S(getOffloadPadding)(s) == UNIMPLEMENTED && S(setOffloadEndOfStream)(s) == UNIMPLEMENTED);
  int64_t position = 0;
  CHECK(S(flushFromFrame)(s, 0, &position) == ILLEGAL && AAudio_getFlushFromFrameSupport(b) == 0);
  CHECK(S(read)(s, samples, 10, 0) == UNIMPLEMENTED && S(read)(s, NULL, 10, 0) == NULL_);
  CHECK(S(write)(s, NULL, 10, 0) == NULL_ && S(write)(s, samples, -1, 0) == ILLEGAL && S(write)(s, samples, 0, 0) == 0);
  CHECK(S(write)(s, samples, 0x7FFFFFFF, 0) == OUT_OF_RANGE);
  CHECK(S(getPlaybackParameters)(s, &play) == 0 && play.speed == 1 && play.pitch == 1 && play.stretch == 0 && play.fallback == 2);
  play.pitch = play.speed = 2;
  CHECK(S(setPlaybackParameters)(s, &play) == 0 && S(getPlaybackParameters)(s, &play) == 0 && play.pitch == 2);
  play.pitch = 5;
  CHECK(S(setPlaybackParameters)(s, &play) == ILLEGAL);
  play.pitch = 1;
  CHECK(S(setPlaybackParameters)(s, &play) == UNIMPLEMENTED);
  CHECK(S(close)(s) == 0);

  // Positions of the channels, unspecified for a count; the tags of the system API.
  B(setChannelMask)(b, 0x3F /* 5.1 */);
  B(setPrivacySensitive)(b, 0);
  CHECK(B(addTag)(b, "b=2") == 0 && B(addTag)(b, "a=1") == 0 && B(addTag)(b, NULL) == ILLEGAL);
  CHECK(B(openStream)(b, &s) == 0);
  CHECK(S(getChannelMask)(s) == 0x3F && S(getChannelCount)(s) == 6 && !S(isPrivacySensitive)(s));
  CHECK(S(obtainTags)(s, &tags) == 2 && strcmp(tags[0], "a=1") == 0 && strcmp(tags[1], "b=2") == 0);
  S(destroyTags)(s, tags);
  CHECK(S(close)(s) == 0);
  B(clearTags)(b);
  B(setChannelCount)(b, 2);
  B(setBufferCapacityInFrames)(b, 5000);
  CHECK(B(openStream)(b, &s) == 0);
  CHECK(S(getChannelMask)(s) == 0 && S(getBufferCapacityInFrames)(s) == 5000 && S(close)(s) == 0);

  CHECK(strcmp(AAudio_convertResultToText(0), "AAUDIO_OK") == 0);
  CHECK(strcmp(AAudio_convertResultToText(INVALID_STATE), "AAUDIO_ERROR_INVALID_STATE") == 0);
  CHECK(strcmp(AAudio_convertResultToText(-897), "Unrecognized") == 0 && strcmp(AAudio_convertStreamStateToText(14), "Unrecognized") == 0);
  CHECK(strcmp(AAudio_convertStreamStateToText(PAUSING), "AAUDIO_STREAM_STATE_PAUSING") == 0);
  CHECK(strcmp(AAudio_convertStreamStateToText(13), "AAUDIO_STREAM_STATE_DISCONNECTED") == 0);
  return B(delete)(b) == 0 && B(delete)(NULL) == NULL_ ? 0 : __LINE__;
}

#define REFUSED(setter, value, error, usual) do { \
    B(setter)(b, value); \
    CHECK(B(openStream)(b, &s) == error); \
    B(setter)(b, usual); \
  } while (0)

int refused_parameters(void) {
  Builder* b;
  Stream* s = NULL;
  CHECK(AAudio_createStreamBuilder(&b) == 0);
  CHECK(B(openStream)(b, NULL) == NULL_);
  REFUSED(setChannelCount, 13, OUT_OF_RANGE, 0);
  REFUSED(setChannelCount, -1, OUT_OF_RANGE, 0);
  REFUSED(setChannelMask, 0x5, ILLEGAL, 0);
  REFUSED(setChannelMask, 0x80000005, ILLEGAL, 0);
  REFUSED(setDeviceId, -1, OUT_OF_RANGE, 0);
  REFUSED(setSharingMode, 2, ILLEGAL, 1);
  REFUSED(setFormat, 13, INVALID_FORMAT, 0);
  REFUSED(setFormat, -1, INVALID_FORMAT, 0);
  REFUSED(setSampleRate, 7999, INVALID_RATE, 0);
  REFUSED(setSampleRate, 1600001, INVALID_RATE, 0);
  REFUSED(setBufferCapacityInFrames, -1, OUT_OF_RANGE, 0);
  REFUSED(setBufferCapacityInFrames, 0x7FFFFFFF, INTERNAL, 0);
  REFUSED(setDirection, 2, ILLEGAL, 0);
  REFUSED(setUsage, 7, ILLEGAL, 0);
  REFUSED(setContentType, 5, ILLEGAL, 0);
  REFUSED(setSpatializationBehavior, 3, ILLEGAL, 0);
  REFUSED(setInputPreset, 2, ILLEGAL, 0);
  REFUSED(setAllowedCapturePolicy, 4, ILLEGAL, 0);
  REFUSED(setPerformanceMode, 14, ILLEGAL, NONE);
  REFUSED(setPerformanceMode, OFFLOADED, ILLEGAL, NONE);
  REFUSED(setFramesPerDataCallback, -1, OUT_OF_RANGE, 0);
  REFUSED(setFramesPerDataCallback, 1024 * 1024 + 1, OUT_OF_RANGE, 0);
  REFUSED(setDirection, INPUT, INTERNAL, 0);  // no RECORD_AUDIO permission
  CHECK(s == NULL);

  CHECK(AAudio_getMMapPolicy() == 0 && AAudio_setMMapPolicy(4) == ILLEGAL && AAudio_setMMapPolicy(3 /* ALWAYS */) == 0);
  CHECK(AAudio_getMMapPolicy() == 3 && B(openStream)(b, &s) == NO_SERVICE);
  CHECK(AAudio_setMMapPolicy(0) == 0 && B(openStream)(b, &s) == 0 && S(close)(s) == 0);
  CHECK(AAudio_getPlatformMMapPolicy(2 /* speaker */, 0) == 1 && AAudio_getPlatformMMapExclusivePolicy(15 /* microphone */, 1) == 1);
  CHECK(AAudio_getPlatformMMapPolicy(15, 0) == ILLEGAL && AAudio_getPlatformMMapPolicy(2, 2) == ILLEGAL);
  return B(delete)(b) == 0 ? 0 : __LINE__;
}

// --- Calls from the callback ----------------------------------------------------------------------

// Its own stream refuses to be changed there; another one, and the getters, do not.
static int32_t meddle(Stream* s, void* context, void* audio, int32_t frames) {
  struct Player* p = context;
  memset(audio, 0, (size_t)frames * p->channels * 2);
  const int call = p->calls;
  if (call == 0) {
    p->results[0] = S(requestStart)(s) == INVALID_STATE && S(requestPause)(s) == INVALID_STATE && S(requestStop)(s) == INVALID_STATE;
    p->results[1] = S(requestFlush)(s) == INVALID_STATE && S(close)(s) == INVALID_STATE && S(release)(s) == INVALID_STATE;
    p->results[2] = S(getState)(s) == STARTING && S(getFramesWritten)(s) == 0 && S(getFramesRead)(s) == 0;
    p->results[3] = S(write)(s, audio, 1, 0) == INVALID_STATE;
    p->results[4] = S(requestStart)(p->other) == 0;
  }
  if (!p->results[7] && S(getState)(s) == STARTED) {  // the first calls fill the buffer: nothing is played yet
    p->results[5] = S(write)(p->other, audio, 100, 0) == 100;
    p->results[6] = S(requestStop)(p->other) == 0;
    p->results[7] = S(close)(p->other) == 0;
  }
  SET(p->calls, call + 1);
  return 0;
}

int calls_from_callbacks(void) {
  struct Player* p = &player;
  Builder* b;
  Stream* other;
  CHECK(AAudio_createStreamBuilder(&b) == 0);
  B(setFormat)(b, I16);
  B(setChannelCount)(b, 1);
  CHECK(B(openStream)(b, &other) == 0);
  int failed = start_player(p, b, 1, I16, 0, meddle);
  if (failed) return failed;
  p->other = other;
  CHECK(S(requestStart)(p->stream) == 0);
  WAIT(GET(p->results[7]));
  WAIT(GET(p->calls) >= 6);
  for (int i = 0; i < 8; i++) {
    if (!p->results[i]) return 1000 + i;
  }
  // A pause ends the calls, a new start brings them back.
  CHECK(S(requestPause)(p->stream) == 0 && wait_state(p->stream, PAUSING, PAUSED));
  usleep(30000);
  const int calls = GET(p->calls);
  usleep(50000);
  CHECK(GET(p->calls) == calls);
  CHECK(S(requestStart)(p->stream) == 0);
  WAIT(GET(p->calls) > calls + 2);
  CHECK(S(close)(p->stream) == 0);  // while it plays
  const int last = GET(p->calls);
  usleep(50000);
  CHECK(GET(p->calls) == last);
  return B(delete)(b) == 0 ? 0 : __LINE__;
}

// A thread blocked in a write is let go by a stop.
static void* write_a_lot(void* context) {
  Stream* s = context;
  long total = 0;
  for (int32_t n = 48000; n == 48000;) total += n = S(write)(s, samples, 48000, SECOND * 100);
  return (void*)total;
}
int stop_during_write(void) {
  Builder* b;
  Stream* s;
  long thread;
  void* written;
  memset(samples, 0, sizeof samples);
  CHECK(AAudio_createStreamBuilder(&b) == 0);
  B(setChannelCount)(b, 1);
  CHECK(B(openStream)(b, &s) == 0 && B(delete)(b) == 0);
  CHECK(S(requestStart)(s) == 0 && pthread_create(&thread, NULL, write_a_lot, s) == 0);
  WAIT(S(getFramesRead)(s) > 4800);
  CHECK(S(requestStop)(s) == 0);
  CHECK(pthread_join(thread, &written) == 0);
  CHECK((long)written > 4800 && (long)written % 48000 != 0 && S(getFramesWritten)(s) == (long)written);
  return S(close)(s) == 0 ? 0 : __LINE__;
}

// `count` streams opened, played and closed while another one plays.
int open_and_close(int count) {
  static struct Player background;
  Builder* b;
  CHECK(AAudio_createStreamBuilder(&b) == 0);
  B(setPerformanceMode)(b, LOW_LATENCY);
  int failed = start_player(&background, b, 2, FLOAT, 1 << 30, give);
  if (failed) return failed;
  CHECK(S(requestStart)(background.stream) == 0);
  for (int i = 0; i < count; i++) {
    struct Player* p = &player;
    failed = start_player(p, b, 1, I16, i % 3 == 0 ? 480 : 1 << 30, give);
    if (failed) return failed;
    CHECK(S(requestStart)(p->stream) == 0);
    usleep(i % 5 * 1000);
    if (i % 4 == 1) CHECK(S(requestStop)(p->stream) == 0);
    if (i % 4 == 2) CHECK(S(requestPause)(p->stream) == 0 || S(getState)(p->stream) >= STOPPING);
    CHECK(S(close)(p->stream) == 0);
    const int calls = GET(p->calls);
    if (i % 20 == 0) {
      usleep(20000);
      CHECK(GET(p->calls) == calls);  // none after close
    }
  }
  const int calls = GET(background.calls);
  WAIT(GET(background.calls) > calls + 2);
  CHECK(S(close)(background.stream) == 0);
  return B(delete)(b) == 0 ? 0 : __LINE__;
}

// --- Recording ------------------------------------------------------------------------------------

// What the last stream gave, for the test to look at: its first channel, of full scale 1.
float recorded[4 * 48000];
int recorded_frames;

static float sample_at(const uint8_t* p, int format) {
  union { float f; int32_t i; uint32_t u; } v = {0};
  for (int b = 0, bytes = format == I16 ? 2 : format == I24 ? 3 : 4; b < bytes; b++) v.u |= (uint32_t)p[b] << (8 * (4 - bytes + b));
  return format == FLOAT ? v.f : (float)(v.i / 2147483648.);
}
// 0 when the other channels are wrong or when there is no more room. The microphone has one channel: two have it both,
// and of more, which have no place, only the first.
static int keep(const void* data, int frames, int channels, int format) {
  const int bytes = format == I16 ? 2 : format == I24 ? 3 : 4;
  const uint8_t* p = data;
  for (int i = 0; i < frames; i++, p += channels * bytes) {
    if (recorded_frames == (int)(sizeof recorded / sizeof *recorded)) return 0;
    const float x = recorded[recorded_frames++] = sample_at(p, format);
    for (int c = 1; c < channels; c++) {
      if (sample_at(p + c * bytes, format) != (channels == 2 ? x : 0)) return 0;
    }
  }
  return 1;
}
static Builder* input_builder(int rate, int channels, int format) {
  Builder* b;
  if (AAudio_createStreamBuilder(&b) != 0) return NULL;
  B(setDirection)(b, INPUT);
  B(setSampleRate)(b, rate);
  B(setChannelCount)(b, channels);
  B(setFormat)(b, format);
  return b;
}

int record_by_read(int rate, int channels, int format, int frames) {
  Stream* s;
  Builder* b = input_builder(rate, channels, format);
  CHECK(b);
  recorded_frames = 0;
  B(setPerformanceMode)(b, LOW_LATENCY);
  B(setBufferCapacityInFrames)(b, rate);  // a second: the test may be late
  CHECK(B(openStream)(b, &s) == 0 && B(delete)(b) == 0);
  CHECK(S(getDirection)(s) == INPUT && S(getSampleRate)(s) == rate && S(getChannelCount)(s) == channels && S(getFormat)(s) == format);
  CHECK(S(getPerformanceMode)(s) == NONE && S(getBufferCapacityInFrames)(s) == rate && S(getBufferSizeInFrames)(s) == rate);
  CHECK(S(getFramesPerBurst)(s) == (rate * 20 + 999) / 1000);
  CHECK(S(getState)(s) == OPEN && S(read)(s, samples, 10, SECOND) == 0);
  CHECK(S(requestStart)(s) == 0);
  while (recorded_frames < frames) {
    const int left = frames - recorded_frames, n = left < 700 ? left : 700;
    CHECK(S(read)(s, samples, n, SECOND) == n && keep(samples, n, channels, format));
  }
  CHECK(S(getState)(s) == STARTED && S(getFramesRead)(s) == frames && S(getFramesWritten)(s) >= frames);
  struct timespec now;
  int64_t position, time;
  CHECK(S(getTimestamp)(s, 1, &position, &time) == 0 && clock_gettime(1, &now) == 0);
  const int64_t age = now.tv_sec * SECOND + now.tv_nsec - time;
  CHECK(position >= frames && age >= 0 && age < SECOND / 2);
  CHECK(S(requestStop)(s) == 0 && wait_state(s, STOPPING, STOPPED));
  return S(close)(s) == 0 ? 0 : __LINE__;
}

static int32_t take(Stream* s, void* context, void* audio, int32_t frames) {
  struct Player* p = context;
  SET(p->calls, p->calls + 1);
  if (pthread_self() != p->thread) p->other_thread = 1;
  if (p->expected && frames != p->expected) p->wrong_size = frames;
  if (!keep(audio, frames, p->channels, p->format)) p->wrong_size = -1;
  p->left -= frames;
  if (p->left > 0) return 0;
  SET(p->stopped, 1);
  return 1;  // STOP
}
// 100 frames at most, nothing one time out of five: the rest is to come again.
static int32_t take_some(Stream* s, void* context, void* audio, int32_t frames) {
  struct Player* p = context;
  SET(p->calls, p->calls + 1);
  if (p->left <= 0) {
    SET(p->stopped, 1);
    return -1;
  }
  int n = p->calls % 5 == 0 ? 0 : frames < 100 ? frames : 100;
  if (n > p->left) n = p->left;
  if (!keep(audio, n, p->channels, p->format)) p->wrong_size = -1;
  p->left -= n;
  return n;
}
static int32_t lost_with;
static void lost(Stream* s, void* context, int32_t error) { SET(lost_with, error); }

static int start_recorder(struct Player* p, Builder* b, int channels, int format, int frames, int partial) {
  memset(p, 0, sizeof *p);
  p->channels = channels;
  p->format = format;
  p->left = frames;
  p->thread = pthread_self();
  recorded_frames = 0;
  SET(lost_with, 0);
  B(setErrorCallback)(b, lost, p);
  if (partial) CHECK(B(setPartialDataCallback)(b, take_some, p) == 0);
  else B(setDataCallback)(b, take, p);
  CHECK(B(openStream)(b, &p->stream) == 0);
  return 0;
}

int record_by_callback(int channels, int format, int per_callback, int partial, int frames) {
  struct Player* p = &player;
  Builder* b = input_builder(48000, channels, format);
  CHECK(b);
  B(setBufferCapacityInFrames)(b, 48000);
  if (per_callback) B(setFramesPerDataCallback)(b, per_callback);
  int failed = start_recorder(p, b, channels, format, frames, partial);
  if (failed) return failed;
  CHECK(B(delete)(b) == 0);
  Stream* s = p->stream;
  p->expected = partial ? 0 : per_callback ? per_callback : S(getFramesPerBurst)(s);
  CHECK(S(getFramesPerDataCallback)(s) == per_callback && S(read)(s, samples, 10, 0) == INVALID_STATE);
  usleep(30000);
  CHECK(GET(p->calls) == 0);
  CHECK(S(requestStart)(s) == 0);
  WAIT(GET(p->stopped));
  CHECK(wait_state(s, STARTED, STOPPING) || S(getState)(s) == STOPPED);
  CHECK(wait_state(s, STOPPING, STOPPED));
  const int calls = GET(p->calls);
  usleep(60000);
  CHECK(GET(p->calls) == calls && p->other_thread == !partial && p->wrong_size == 0 && GET(lost_with) == 0);
  // The call that stops the stream took its frames: they are not counted.
  CHECK(partial ? S(getFramesRead)(s) == frames : S(getFramesRead)(s) == recorded_frames - p->expected);
  CHECK(S(getFramesWritten)(s) >= S(getFramesRead)(s));
  return S(close)(s) == 0 ? 0 : __LINE__;
}

// What a stream says when nothing is asked, what it refuses, and its states.
int record_states(int device) {
  Stream* s;
  Builder* b;
  struct Playback playback = {0, 0, 1, 1};
  int32_t ids[2] = {0}, count = 2;
  CHECK(AAudio_createStreamBuilder(&b) == 0);
  B(setDirection)(b, INPUT);
  CHECK(B(openStream)(b, &s) == 0);
  CHECK(S(getSampleRate)(s) == 48000 && S(getChannelCount)(s) == 2 && S(getFormat)(s) == FLOAT && S(getChannelMask)(s) == 3);
  CHECK(S(getInputPreset)(s) == 6 /* VOICE_RECOGNITION */ && !S(isPrivacySensitive)(s) && S(getSessionId)(s) == -1);
  CHECK(S(getSharingMode)(s) == 1 && !S(isMMapUsed)(s) && S(getXRunCount)(s) == 0);
  CHECK(S(getHardwareSampleRate)(s) == 48000 && S(getHardwareChannelCount)(s) == 1 && S(getHardwareFormat)(s) == I16);
  CHECK(S(getDeviceId)(s) == device && S(getDeviceIds)(s, ids, &count) == 0 && count == 1 && ids[0] == device);
  CHECK(S(getBufferCapacityInFrames)(s) == 3 * 960 && S(setBufferSizeInFrames)(s, 100) == 3 * 960);

  CHECK(S(requestPause)(s) == UNIMPLEMENTED && S(requestFlush)(s) == UNIMPLEMENTED);
  CHECK(S(setPlaybackParameters)(s, &playback) == ILLEGAL && S(getPlaybackParameters)(s, &playback) == ILLEGAL);
  CHECK(S(write)(s, samples, 10, 0) == UNIMPLEMENTED);
  CHECK(S(read)(s, NULL, 10, 0) == NULL_ && S(read)(s, samples, -1, 0) == ILLEGAL && S(read)(s, samples, 0, 0) == 0);

  CHECK(S(requestStop)(s) == 0 && S(getState)(s) == STOPPED);
  for (int i = 0; i < 3; i++) {
    CHECK(S(requestStart)(s) == 0 && S(requestStart)(s) == INVALID_STATE);
    CHECK(S(read)(s, samples, 1000, SECOND) == 1000);
    CHECK(S(getState)(s) == STARTED && S(getFramesRead)(s) == 1000 * (i + 1) && S(getFramesWritten)(s) >= 1000 * (i + 1));
    CHECK(S(requestPause)(s) == UNIMPLEMENTED && S(requestStop)(s) == 0 && wait_state(s, STOPPING, STOPPED));
  }
  CHECK(S(requestStart)(s) == 0 && S(close)(s) == 0);  // while it records

  B(setInputPreset)(b, 5 /* CAMCORDER */);
  B(setSessionId)(b, 0 /* ALLOCATE */);
  CHECK(B(openStream)(b, &s) == 0 && S(isPrivacySensitive)(s) && S(getInputPreset)(s) == 5 && S(getSessionId)(s) > 0);
  CHECK(S(close)(s) == 0);
  B(setPrivacySensitive)(b, 0);
  CHECK(B(openStream)(b, &s) == 0 && !S(isPrivacySensitive)(s) && S(close)(s) == 0);
  return B(delete)(b) == 0 ? 0 : __LINE__;
}

// The system does not open the stream, or does not start it.
int record_refused(int opened, int started) {
  Stream* s = NULL;
  Builder* b = input_builder(48000, 1, I16);
  CHECK(b && B(openStream)(b, &s) == opened && B(delete)(b) == 0);
  if (opened != 0) return s ? __LINE__ : 0;
  CHECK(S(requestStart)(s) == started && S(getState)(s) == OPEN);
  return S(close)(s) == 0 ? 0 : __LINE__;
}

// The microphone goes away while the stream records.
int record_lost(int by_callback) {
  struct Player* p = &player;
  Builder* b = input_builder(48000, 1, FLOAT);
  CHECK(b);
  if (by_callback) {
    int failed = start_recorder(p, b, 1, FLOAT, 1 << 30, 0);
    if (failed) return failed;
    CHECK(S(requestStart)(p->stream) == 0);
    WAIT(GET(lost_with) == DISCONNECTED);
    CHECK(p->calls > 0 && p->wrong_size == 0);
  } else {
    memset(p, 0, sizeof *p);
    CHECK(B(openStream)(b, &p->stream) == 0 && S(requestStart)(p->stream) == 0);
    int n, all = 0;
    while ((n = S(read)(p->stream, samples, 480, SECOND)) == 480) all += n;
    if (n >= 0) n = S(read)(p->stream, samples, 480, SECOND);
    CHECK(n == DISCONNECTED && all > 0);
  }
  CHECK(S(getState)(p->stream) == DISCONNECTED_STATE && S(requestStart)(p->stream) == INVALID_STATE);
  CHECK(S(close)(p->stream) == 0);
  return B(delete)(b) == 0 ? 0 : __LINE__;
}

static int32_t meddle_with_input(Stream* s, void* context, void* audio, int32_t frames) {
  struct Player* p = context;
  if (p->calls == 0) {
    p->results[0] = S(requestStart)(s) == INVALID_STATE && S(requestStop)(s) == INVALID_STATE && S(close)(s) == INVALID_STATE;
    p->results[1] = S(read)(s, samples, 1, 0) == INVALID_STATE && S(getFramesRead)(s) == 0 && S(getFramesWritten)(s) >= frames;
    p->results[2] = S(requestStart)(p->other) == 0;
  }
  if (p->calls == 3) p->results[3] = S(read)(p->other, samples, 100, SECOND) == 100;
  if (p->calls == 4) p->results[4] = S(requestStop)(p->other) == 0 && S(close)(p->other) == 0;
  SET(p->calls, p->calls + 1);
  return 0;
}
int record_calls_from_callbacks(void) {
  struct Player* p = &player;
  Builder* b = input_builder(48000, 1, I16);
  CHECK(b);
  memset(p, 0, sizeof *p);
  CHECK(B(openStream)(b, &p->other) == 0);
  B(setDataCallback)(b, meddle_with_input, p);
  CHECK(B(openStream)(b, &p->stream) == 0 && B(delete)(b) == 0);
  CHECK(S(requestStart)(p->stream) == 0);
  WAIT(GET(p->calls) > 6);
  CHECK(p->results[0]);
  CHECK(p->results[1]);
  CHECK(p->results[2]);
  CHECK(p->results[3]);
  CHECK(p->results[4]);
  return S(close)(p->stream) == 0 ? 0 : __LINE__;
}

static int32_t meddle_not(Stream* s, void* context, void* audio, int32_t frames) {
  struct Player* p = context;
  SET(p->calls, p->calls + 1);
  return 0;
}
// `count` streams opened, started and closed while another one records.
int record_open_and_close(int count) {
  static struct Player background;
  Builder* b = input_builder(48000, 1, I16);
  CHECK(b);
  struct Player* p = &background;
  memset(p, 0, sizeof *p);
  B(setDataCallback)(b, meddle_not, p);
  CHECK(B(openStream)(b, &p->stream) == 0 && S(requestStart)(p->stream) == 0);
  for (int i = 0; i < count; i++) {
    p = &player;
    memset(p, 0, sizeof *p);
    B(setDataCallback)(b, meddle_not, p);
    B(setFramesPerDataCallback)(b, i % 3 * 100);
    CHECK(B(openStream)(b, &p->stream) == 0 && S(requestStart)(p->stream) == 0);
    usleep(i % 5 * 8000);
    if (i % 2) CHECK(S(requestStop)(p->stream) == 0);
    CHECK(S(close)(p->stream) == 0);
    const int calls = GET(p->calls);
    if (i % 20 == 0) {
      usleep(30000);
      CHECK(GET(p->calls) == calls);  // none after close
    }
  }
  CHECK(B(delete)(b) == 0 && GET(background.calls) > 0);
  return S(close)(background.stream) == 0 ? 0 : __LINE__;
}
