// libnativesensors.so: an activity without Java code (android.app.NativeActivity) that reads the sensors by
// ASensorManager, as games and engines do: what they are, one read by the identifier of its queue, one by a callback, its
// rate changed, then the silence while the application is behind another screen and what comes when it is back. The
// platform's functions are declared here (android/sensor.h, android/looper.h), without the NDK's headers. Built by
// samples/CMakeLists.txt.
#include <stddef.h>
#include <stdint.h>

extern int __android_log_print(int prio, const char* tag, const char* fmt, ...);
extern int pthread_create(long* thread, const void* attr, void* (*fn)(void*), void* arg);
extern int creat(const char* path, unsigned mode);
extern int close(int fd);
extern int snprintf(char* to, size_t size, const char* fmt, ...);
typedef struct { int64_t seconds, nanos; } Time;
extern int clock_gettime(int clock, Time* time);
#define LOG(...) __android_log_print(4 /* INFO */, "native-sensors", __VA_ARGS__)

typedef struct ANativeActivity {
  void *callbacks, *vm, *env, *clazz;
  const char* internalDataPath;
} ANativeActivity;

typedef struct ALooper ALooper;
extern ALooper* ALooper_prepare(int opts);
extern int ALooper_pollOnce(int timeout, int* fd, int* events, void** data);

typedef struct ASensorManager ASensorManager;
typedef struct ASensorEventQueue ASensorEventQueue;
typedef struct ASensor ASensor;
typedef struct {
  int32_t version, sensor, type, reserved0;
  int64_t timestamp;
  union {
    float data[16];
    struct { float v[3]; int8_t status; } vector;
  };
  uint32_t flags;
  int32_t reserved1[3];
} ASensorEvent;
extern ASensorManager* ASensorManager_getInstanceForPackage(const char* package);
extern int ASensorManager_getSensorList(ASensorManager*, ASensor const* const** list);
extern ASensor const* ASensorManager_getDefaultSensor(ASensorManager*, int type);
extern ASensor const* ASensorManager_getDefaultSensorEx(ASensorManager*, int type, _Bool wakeUp);
extern ASensorEventQueue* ASensorManager_createEventQueue(ASensorManager*, ALooper*, int ident, int (*callback)(int, int, void*), void*);
extern int ASensorManager_destroyEventQueue(ASensorManager*, ASensorEventQueue*);
extern int ASensorEventQueue_registerSensor(ASensorEventQueue*, ASensor const*, int32_t period, int64_t latency);
extern int ASensorEventQueue_enableSensor(ASensorEventQueue*, ASensor const*);
extern int ASensorEventQueue_disableSensor(ASensorEventQueue*, ASensor const*);
extern int ASensorEventQueue_setEventRate(ASensorEventQueue*, ASensor const*, int32_t usec);
extern int ASensorEventQueue_hasEvents(ASensorEventQueue*);
extern ptrdiff_t ASensorEventQueue_getEvents(ASensorEventQueue*, ASensorEvent*, size_t count);
extern const char* ASensor_getName(ASensor const*);
extern const char* ASensor_getStringType(ASensor const*);
extern int ASensor_getType(ASensor const*);
extern int ASensor_getMinDelay(ASensor const*);
extern int ASensor_getReportingMode(ASensor const*);
extern float ASensor_getResolution(ASensor const*);

enum { kIdent = 7, kAccelerometer = 1, kLight = 5 };

static int64_t now_ms(void) {
  Time t;
  clock_gettime(1 /* MONOTONIC */, &t);
  return t.seconds * 1000 + t.nanos / 1000000;
}

// For the probe (aa.host.NativeSensorsProbe).
static void tell(ANativeActivity* activity, const char* name) {
  char path[512];
  snprintf(path, sizeof path, "%s/%s", activity->internalDataPath, name);
  close(creat(path, 0600));
}

typedef struct {
  ASensorEventQueue* queue;
  int count, ordered;
  int64_t first, last;
  ASensorEvent sample;
} Reader;

static void read_all(Reader* r) {
  ASensorEvent events[8];
  ptrdiff_t n;
  while ((n = ASensorEventQueue_getEvents(r->queue, events, 8)) > 0) {
    for (ptrdiff_t i = 0; i < n; i++) {
      if (r->count++ == 0) r->first = events[i].timestamp;
      else if (events[i].timestamp <= r->last) r->ordered = 0;
      r->last = events[i].timestamp;
      r->sample = events[i];
    }
  }
}
// Until `count` events came by the identifier, for `ms` at most; the mean time between them in microseconds, 0: not all,
// or a single one (r->count tells).
static int64_t collect(Reader* r, int count, int ms) {
  const int64_t end = now_ms() + ms;
  r->count = 0;
  r->ordered = 1;
  while (r->count < count && now_ms() < end) {
    void* data = 0;
    if (ALooper_pollOnce(100, 0, 0, &data) == kIdent && data == r) read_all(r);
  }
  return r->count < count ? 0 : (r->last - r->first) / 1000 / (r->count - 1 ? r->count - 1 : 1);
}

typedef struct {
  ASensorEventQueue* queue;
  int count, values[4];
} Lights;
static int on_light(int fd, int events, void* data) {
  Lights* l = data;
  ASensorEvent event;
  while (ASensorEventQueue_getEvents(l->queue, &event, 1) == 1) {
    if (l->count < 4) l->values[l->count] = event.type == kLight ? (int)event.data[0] : -1;
    l->count++;
  }
  return 1;
}
static void await_lights(const Lights* l, int count) {
  const int64_t end = now_ms() + 20000;
  while (l->count < count && now_ms() < end) ALooper_pollOnce(100, 0, 0, 0);
}

static void* read_sensors(void* arg) {
  ANativeActivity* activity = arg;
  ALooper* looper = ALooper_prepare(1 /* ALLOW_NON_CALLBACKS */);
  ASensorManager* manager = ASensorManager_getInstanceForPackage("com.anyandroid.samples.nativesensors");
  ASensor const* const* list = 0;
  const int count = ASensorManager_getSensorList(manager, &list);
  LOG("%d capteurs", count);
  for (int i = 0; i < count; i++) {
    LOG("%d %s, « %s », %d µs, mode %d, résolution %d/1000", ASensor_getType(list[i]), ASensor_getStringType(list[i]),
        ASensor_getName(list[i]), ASensor_getMinDelay(list[i]), ASensor_getReportingMode(list[i]),
        (int)(ASensor_getResolution(list[i]) * 1000 + 0.5f));
  }
  ASensor const* accelerometer = ASensorManager_getDefaultSensor(manager, kAccelerometer);
  ASensor const* light = ASensorManager_getDefaultSensorEx(manager, kLight, 0);
  LOG("gyroscope %d, lumière qui réveille %d", ASensorManager_getDefaultSensor(manager, 4) != 0,
      ASensorManager_getDefaultSensorEx(manager, kLight, 1) != 0);

  Reader moves = {0};
  moves.queue = ASensorManager_createEventQueue(manager, looper, kIdent, 0, &moves);
  LOG("refus : période %d, non activé %d, rien à lire %d", ASensorEventQueue_registerSensor(moves.queue, accelerometer, -1, 0),
      ASensorEventQueue_setEventRate(moves.queue, accelerometer, 20000), ASensorEventQueue_hasEvents(moves.queue));
  const int registered = ASensorEventQueue_registerSensor(moves.queue, accelerometer, 0, 0);
  int64_t fastest = collect(&moves, 100, 20000);
  LOG("accéléromètre : %d, %s : %d %d %d /100, précision %d, dans l'ordre %d", registered, fastest ? "100 mesures" : "rien",
      (int)(moves.sample.data[0] * 100), (int)(moves.sample.data[1] * 100), (int)(moves.sample.data[2] * 100),
      moves.sample.vector.status, moves.ordered);
  for (int i = 0; i < 40 && fastest >= 4000; i++) {
    const int64_t pace = collect(&moves, 20, 5000);
    if (pace && pace < fastest) fastest = pace;
  }
  LOG("au plus vite : %s", fastest >= 2300 && fastest < 4000 ? "plus de 250 Hz" : "moins");
  const int slowed = ASensorEventQueue_setEventRate(moves.queue, accelerometer, 50000);
  collect(&moves, 2, 5000);
  LOG("ralenti : %d, %s", slowed, collect(&moves, 10, 20000) >= 45000 ? "20 Hz au plus" : "trop vite");

  Lights lights = {0};
  lights.queue = ASensorManager_createEventQueue(manager, looper, 0, on_light, &lights);
  const int enabled = ASensorEventQueue_enableSensor(lights.queue, light);
  await_lights(&lights, 2);
  LOG("lumière : %d, %d puis %d", enabled, lights.values[0], lights.values[1]);

  tell(activity, "pret");
  int64_t end = now_ms() + 30000;
  do collect(&moves, 1, 1000);
  while (moves.count && now_ms() < end);
  LOG("derrière l'écran d'accueil : %s", moves.count ? "encore des mesures" : "silence");
  tell(activity, "silence");
  const int back = collect(&moves, 5, 30000) != 0;
  await_lights(&lights, 3);
  LOG("revenue : %d, lumière %d", back, lights.values[2]);

  const int disabled = ASensorEventQueue_disableSensor(moves.queue, accelerometer);
  read_all(&moves);
  collect(&moves, 1, 300);
  LOG("arrêt : %d, %d mesure, encore %d ; fin %d %d", disabled, moves.count, ASensorEventQueue_disableSensor(moves.queue, accelerometer),
      ASensorManager_destroyEventQueue(manager, moves.queue), ASensorManager_destroyEventQueue(manager, lights.queue));
  tell(activity, "fini");
  return 0;
}

void ANativeActivity_onCreate(ANativeActivity* activity, void* saved, size_t size) {
  long thread;
  pthread_create(&thread, 0, read_sensors, activity);
}
