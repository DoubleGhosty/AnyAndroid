// libnativecamera.so: an activity without Java code (android.app.NativeActivity) that has the camera by libcamera2ndk, as
// games, scanners and engines do. Refused without the permission, it asks until it may; then it lists the camera and what
// it is, takes a preview into an AImageReader and a photograph into another, tells in which order it is called back, what
// is refused, windows that share a stream, how a session and a device end; then it opens the camera again and shows it in its window. The platform's
// functions are declared here (camera/NdkCamera*.h, media/NdkImageReader.h), without the NDK's headers. Built by
// samples/CMakeLists.txt.
#include <stddef.h>
#include <stdint.h>

extern int __android_log_print(int prio, const char* tag, const char* fmt, ...);
extern int pthread_create(long* thread, const void* attr, void* (*fn)(void*), void* arg);
typedef struct { int32_t state[10]; } pthread_mutex_t;
extern int pthread_mutex_lock(pthread_mutex_t*);
extern int pthread_mutex_unlock(pthread_mutex_t*);
extern int usleep(unsigned microseconds);
extern int creat(const char* path, unsigned mode);
extern int close(int fd);
extern int snprintf(char* to, size_t size, const char* fmt, ...);
extern int strcmp(const char*, const char*);
extern void* memcpy(void*, const void*, size_t);
#define LOG(...) __android_log_print(4 /* INFO */, "native-camera", __VA_ARGS__)

typedef struct ANativeWindow ANativeWindow;
typedef struct ANativeActivity ANativeActivity;
typedef struct {
  void *onStart, *onResume, *onSaveInstanceState, *onPause, *onStop, *onDestroy, *onWindowFocusChanged;
  void (*onNativeWindowCreated)(ANativeActivity*, ANativeWindow*);
} ANativeActivityCallbacks;  // the others are not set
struct ANativeActivity {
  ANativeActivityCallbacks* callbacks;
  void *vm, *env, *clazz;
  const char* internalDataPath;
};

// --- camera/NdkCamera*.h --------------------------------------------------------------------------

typedef struct ACameraManager ACameraManager;
typedef struct ACameraDevice ACameraDevice;
typedef struct ACameraMetadata ACameraMetadata;
typedef struct ACameraCaptureSession ACameraCaptureSession;
typedef struct ACaptureRequest ACaptureRequest;
typedef struct ACameraOutputTarget ACameraOutputTarget;
typedef struct ACaptureSessionOutput ACaptureSessionOutput;
typedef struct ACaptureSessionOutputContainer ACaptureSessionOutputContainer;
typedef struct { int count; const char** ids; } ACameraIdList;
typedef struct {
  uint32_t tag;
  uint8_t type;
  uint32_t count;
  union { const uint8_t* u8; const int32_t* i32; const float* f; const int64_t* i64; } data;
} ACameraMetadata_const_entry;
typedef struct {
  void* context;
  void (*onDisconnected)(void*, ACameraDevice*);
  void (*onError)(void*, ACameraDevice*, int);
} ACameraDevice_StateCallbacks;
typedef struct {
  void* context;
  void (*onClosed)(void*, ACameraCaptureSession*);
  void (*onReady)(void*, ACameraCaptureSession*);
  void (*onActive)(void*, ACameraCaptureSession*);
} ACameraCaptureSession_stateCallbacks;
typedef struct {
  void* context;
  void (*onCaptureStarted)(void*, ACameraCaptureSession*, const ACaptureRequest*, int64_t);
  void* onCaptureProgressed;
  void (*onCaptureCompleted)(void*, ACameraCaptureSession*, ACaptureRequest*, const ACameraMetadata*);
  void* onCaptureFailed;
  void (*onCaptureSequenceCompleted)(void*, ACameraCaptureSession*, int, int64_t);
  void (*onCaptureSequenceAborted)(void*, ACameraCaptureSession*, int);
  void* onCaptureBufferLost;
} ACameraCaptureSession_captureCallbacks;
typedef struct {
  void* context;
  void (*onCameraAvailable)(void*, const char*);
  void (*onCameraUnavailable)(void*, const char*);
} ACameraManager_AvailabilityCallbacks;
extern ACameraManager* ACameraManager_create(void);
extern void ACameraManager_delete(ACameraManager*);
extern int ACameraManager_getCameraIdList(ACameraManager*, ACameraIdList**);
extern void ACameraManager_deleteCameraIdList(ACameraIdList*);
extern int ACameraManager_registerAvailabilityCallback(ACameraManager*, const ACameraManager_AvailabilityCallbacks*);
extern int ACameraManager_unregisterAvailabilityCallback(ACameraManager*, const ACameraManager_AvailabilityCallbacks*);
extern int ACameraManager_getCameraCharacteristics(ACameraManager*, const char*, ACameraMetadata**);
extern int ACameraManager_openCamera(ACameraManager*, const char*, ACameraDevice_StateCallbacks*, ACameraDevice**);
extern int ACameraMetadata_getConstEntry(const ACameraMetadata*, uint32_t, ACameraMetadata_const_entry*);
extern int ACameraMetadata_getTagFromName(const ACameraMetadata*, const char*, uint32_t*);
extern void ACameraMetadata_free(ACameraMetadata*);
extern int ACameraDevice_close(ACameraDevice*);
extern int ACameraDevice_createCaptureRequest(const ACameraDevice*, int, ACaptureRequest**);
extern int ACaptureSessionOutputContainer_create(ACaptureSessionOutputContainer**);
extern int ACaptureSessionOutputContainer_add(ACaptureSessionOutputContainer*, const ACaptureSessionOutput*);
extern void ACaptureSessionOutputContainer_free(ACaptureSessionOutputContainer*);
extern int ACaptureSessionOutput_create(ANativeWindow*, ACaptureSessionOutput**);
extern void ACaptureSessionOutput_free(ACaptureSessionOutput*);
extern int ACaptureSessionSharedOutput_create(ANativeWindow*, ACaptureSessionOutput**);
extern int ACaptureSessionSharedOutput_add(ACaptureSessionOutput*, ANativeWindow*);
extern int ACameraCaptureSession_updateSharedOutput(ACameraCaptureSession*, ACaptureSessionOutput*);
extern int ACameraDevice_isSessionConfigurationSupported(const ACameraDevice*, const ACaptureSessionOutputContainer*);
extern int ACameraDevice_createCaptureSession(ACameraDevice*, const ACaptureSessionOutputContainer*,
                                              const ACameraCaptureSession_stateCallbacks*, ACameraCaptureSession**);
extern int ACameraOutputTarget_create(ANativeWindow*, ACameraOutputTarget**);
extern void ACameraOutputTarget_free(ACameraOutputTarget*);
extern int ACaptureRequest_addTarget(ACaptureRequest*, const ACameraOutputTarget*);
extern int ACaptureRequest_setEntry_i32(ACaptureRequest*, uint32_t, uint32_t, const int32_t*);
extern int ACaptureRequest_setUserContext(ACaptureRequest*, void*);
extern int ACaptureRequest_getUserContext(const ACaptureRequest*, void**);
extern void ACaptureRequest_free(ACaptureRequest*);
extern int ACameraCaptureSession_capture(ACameraCaptureSession*, ACameraCaptureSession_captureCallbacks*, int, ACaptureRequest**, int*);
extern int ACameraCaptureSession_setRepeatingRequest(ACameraCaptureSession*, ACameraCaptureSession_captureCallbacks*, int,
                                                     ACaptureRequest**, int*);
extern int ACameraCaptureSession_stopRepeating(ACameraCaptureSession*);
extern void ACameraCaptureSession_close(ACameraCaptureSession*);
enum { PREVIEW = 1, STILL_CAPTURE = 2, LENS_FACING = 0x80005, SENSOR_ORIENTATION = 0xE000E, SENSOR_TIMESTAMP = 0xE0010, JPEG_ORIENTATION = 0x70003,
       STREAMS = 0xD000A };

// --- media/NdkImageReader.h -----------------------------------------------------------------------

typedef struct AImageReader AImageReader;
typedef struct AImage AImage;
extern int AImageReader_new(int32_t, int32_t, int32_t, int32_t, AImageReader**);
extern void AImageReader_delete(AImageReader*);
extern int AImageReader_getWindow(AImageReader*, ANativeWindow**);
extern int AImageReader_acquireNextImage(AImageReader*, AImage**);
extern int AImageReader_acquireLatestImage(AImageReader*, AImage**);
extern void AImage_delete(AImage*);
extern int AImage_getTimestamp(const AImage*, int64_t*);
extern int AImage_getNumberOfPlanes(const AImage*, int32_t*);
extern int AImage_getPlaneData(const AImage*, int, uint8_t**, int*);
extern int AImage_getPlaneRowStride(const AImage*, int, int32_t*);
extern int AImage_getPlanePixelStride(const AImage*, int, int32_t*);
enum { YUV_420_888 = 0x23, JPEG = 0x100 };

// --------------------------------------------------------------------------------------------------

static char refused[512];  // made once refused: the permission may come
static ANativeWindow* volatile window;

// What the callbacks said, in their order, one letter each; repeated ones once.
static pthread_mutex_t lock;
static char said[256];
static int length;
static void say(char c) {
  pthread_mutex_lock(&lock);
  if ((length == 0 || said[length - 1] != c) && length < 255) said[length++] = c;
  pthread_mutex_unlock(&lock);
}
static int has(char c) {
  int found = 0;
  pthread_mutex_lock(&lock);
  for (int i = 0; i < length; i++) found |= said[i] == c;
  pthread_mutex_unlock(&lock);
  return found;
}
static int waited(char c) {
  for (int i = 0; i < 3000 && !has(c); i++) usleep(10000);
  return has(c);
}
static const char* heard(void) {
  static char copy[256];
  pthread_mutex_lock(&lock);
  memcpy(copy, said, 256);
  copy[length] = 0;
  length = 0;
  pthread_mutex_unlock(&lock);
  return copy;
}

static void available(void* context, const char* id) { say(strcmp(id, "0") == 0 ? '+' : '?'); }
static void unavailable(void* context, const char* id) { say(strcmp(id, "0") == 0 ? '-' : '?'); }
static void disconnected(void* context, ACameraDevice* device) { say('D'); }
static void failed(void* context, ACameraDevice* device, int error) { say('E'); }
static ACameraDevice_StateCallbacks states = {NULL, disconnected, failed};
static void closed(void* context, ACameraCaptureSession* session) { say('F'); }
static void ready(void* context, ACameraCaptureSession* session) { say('P'); }
static void active(void* context, ACameraCaptureSession* session) { say('A'); }
static const ACameraCaptureSession_stateCallbacks sessions = {NULL, closed, ready, active};

// The photograph: started, completed, its sequence.
static volatile int64_t photo_started, photo_time;
static volatile int photo_context, photo_orientation = -1;
static void started(void* context, ACameraCaptureSession* session, const ACaptureRequest* request, int64_t timestamp) {
  void* user = NULL;
  ACaptureRequest_getUserContext(request, &user);
  photo_context = user == (void*)&photo_context;
  photo_started = timestamp;
  say('s');
}
static void completed(void* context, ACameraCaptureSession* session, ACaptureRequest* request, const ACameraMetadata* result) {
  ACameraMetadata_const_entry e;
  if (ACameraMetadata_getConstEntry(result, SENSOR_TIMESTAMP, &e) == 0) photo_time = e.data.i64[0];
  if (ACameraMetadata_getConstEntry(result, JPEG_ORIENTATION, &e) == 0) photo_orientation = e.data.i32[0];
  say('c');
}
static void sequence_completed(void* context, ACameraCaptureSession* session, int sequence, int64_t frame) { say('q'); }
static ACameraCaptureSession_captureCallbacks photo = {.onCaptureStarted = started, .onCaptureCompleted = completed,
                                                       .onCaptureSequenceCompleted = sequence_completed};
static void preview_ended(void* context, ACameraCaptureSession* session, int sequence, int64_t frame) { say('Q'); }
static void preview_aborted(void* context, ACameraCaptureSession* session, int sequence) { say('X'); }
static ACameraCaptureSession_captureCallbacks preview = {.onCaptureSequenceCompleted = preview_ended, .onCaptureSequenceAborted = preview_aborted};

static void add_output(ACaptureSessionOutputContainer* all, ANativeWindow* to) {
  ACaptureSessionOutput* output;
  ACaptureSessionOutput_create(to, &output);
  ACaptureSessionOutputContainer_add(all, output);
  ACaptureSessionOutput_free(output);
}
static ACaptureRequest* request(ACameraDevice* device, int template, ANativeWindow* to) {
  ACaptureRequest* r = NULL;
  ACameraOutputTarget* target;
  ACameraDevice_createCaptureRequest(device, template, &r);
  ACameraOutputTarget_create(to, &target);
  ACaptureRequest_addTarget(r, target);
  ACameraOutputTarget_free(target);
  return r;
}

static AImage* next(AImageReader* reader) {
  AImage* image = NULL;
  for (int i = 0; i < 3000 && AImageReader_acquireNextImage(reader, &image) != 0; i++) usleep(10000);
  return image;
}

// {Y, U, V} at some places of a picture as the sensor has it, on its side.
static void show_yuv(AImage* image) {
  static const int at[5][2] = {{100, 100}, {540, 100}, {100, 380}, {540, 380}, {320, 240}};
  uint8_t* plane[3];
  int32_t planes = 0, row[3], pixel[3];
  int size[3];
  char text[160];
  int n = 0;
  AImage_getNumberOfPlanes(image, &planes);
  for (int p = 0; p < 3; p++) {
    AImage_getPlaneData(image, p, &plane[p], &size[p]);
    AImage_getPlaneRowStride(image, p, &row[p]);
    AImage_getPlanePixelStride(image, p, &pixel[p]);
  }
  for (int i = 0; i < 5; i++) {
    const int x = at[i][0], y = at[i][1];
    n += snprintf(text + n, sizeof text - (size_t)n, " %d,%d,%d", plane[0][y * row[0] + x * pixel[0]],
                  plane[1][y / 2 * row[1] + x / 2 * pixel[1]], plane[2][y / 2 * row[2] + x / 2 * pixel[2]]);
  }
  LOG("aperçu : %d plans :%s", planes, text);
}

// The size a JPEG says it has (SOF0), 0 when it is not one.
static int jpeg_size(const uint8_t* d, int size) {
  if (size < 4 || d[0] != 0xFF || d[1] != 0xD8 || d[size - 2] != 0xFF || d[size - 1] != 0xD9) return 0;
  for (int i = 2; i + 9 < size && d[i] == 0xFF; i += 2 + (d[i + 2] << 8 | d[i + 3])) {
    if (d[i + 1] == 0xC0 || d[i + 1] == 0xC2) return (d[i + 7] << 8 | d[i + 8]) * 10000 + (d[i + 5] << 8 | d[i + 6]);
  }
  return 0;
}

static void describe(ACameraManager* manager) {
  ACameraMetadata* m = NULL;
  ACameraMetadata_const_entry facing = {0}, orientation = {0}, streams = {0}, none = {0};
  uint32_t tag = 0;
  LOG("inconnue : %d", ACameraManager_getCameraCharacteristics(manager, "7", &m));
  const int status = ACameraManager_getCameraCharacteristics(manager, "0", &m);
  if (status != 0) {
    LOG("caractéristiques : %d", status);
    return;
  }
  ACameraMetadata_getConstEntry(m, LENS_FACING, &facing);
  ACameraMetadata_getConstEntry(m, SENSOR_ORIENTATION, &orientation);
  ACameraMetadata_getConstEntry(m, STREAMS, &streams);
  int jpegs = 0, blobs = 0;
  for (uint32_t i = 0; i + 3 < streams.count; i += 4) {
    jpegs += streams.data.i32[i] == JPEG;
    blobs += streams.data.i32[i] == 0x21;
  }
  ACameraMetadata_getTagFromName(m, "android.sensor.orientation", &tag);
  LOG("caméra 0 : face %d, capteur %d, tailles JPEG %d, BLOB %d, nom %d, absente %d", facing.count ? facing.data.u8[0] : -1,
      orientation.count ? orientation.data.i32[0] : -1, jpegs > 0, blobs, tag == SENSOR_ORIENTATION,
      ACameraMetadata_getConstEntry(m, SENSOR_TIMESTAMP, &none));
  ACameraMetadata_free(m);
}

static void take(ACameraDevice* device) {
  AImageReader *yuv, *jpeg;
  ANativeWindow *to_yuv, *to_jpeg;
  ACaptureSessionOutputContainer* outputs;
  ACameraCaptureSession* session = NULL;
  AImageReader_new(640, 480, YUV_420_888, 4, &yuv);
  AImageReader_new(1280, 720, JPEG, 2, &jpeg);
  AImageReader_getWindow(yuv, &to_yuv);
  AImageReader_getWindow(jpeg, &to_jpeg);
  ACaptureSessionOutputContainer_create(&outputs);
  add_output(outputs, to_yuv);
  const int supported = ACameraDevice_isSessionConfigurationSupported(device, outputs);
  int status = ACameraDevice_createCaptureSession(device, outputs, &sessions, &session);
  ACaptureRequest* stills = request(device, STILL_CAPTURE, to_jpeg);
  LOG("session : %d, %d ; sortie non configurée : %d", supported, status, ACameraCaptureSession_capture(session, &photo, 1, &stills, NULL));
  // Another session, with both: the first one ends.
  ACameraCaptureSession* before = session;
  add_output(outputs, to_jpeg);
  status = ACameraDevice_createCaptureSession(device, outputs, &sessions, &session);
  int sequence = 5;
  const int late = ACameraCaptureSession_capture(before, &photo, 1, &stills, &sequence);
  ACameraCaptureSession_close(before);
  waited('F');
  LOG("autre session : %d ; la première : %d, suite %d, rappels %s", status, late, sequence, heard());

  ACaptureRequest* repeating = request(device, PREVIEW, to_yuv);
  status = ACameraCaptureSession_setRepeatingRequest(session, &preview, 1, &repeating, NULL);
  AImage* image = next(yuv);
  if (image) {
    show_yuv(image);
    AImage_delete(image);
  }
  const int32_t orientation = 90;
  const int kept = ACaptureRequest_setEntry_i32(stills, JPEG_ORIENTATION, 1, &orientation);
  const int refused_tag = ACaptureRequest_setEntry_i32(stills, SENSOR_ORIENTATION, 1, &orientation);
  const int refused_type = ACaptureRequest_setEntry_i32(stills, 0x70004 /* JPEG_QUALITY, a byte */, 1, &orientation);
  ACaptureRequest_setUserContext(stills, (void*)&photo_context);
  heard();
  const int taken = ACameraCaptureSession_capture(session, &photo, 1, &stills, NULL);
  // The preview goes on: what is not taken must not hold the camera.
  for (int i = 0; i < 3000 && !has('q'); i++) {
    if (AImageReader_acquireLatestImage(yuv, &image) == 0) AImage_delete(image);
    usleep(10000);
  }
  image = next(jpeg);
  uint8_t* data = NULL;
  int size = 0, planes = 0;
  int64_t when = 0;
  if (image) {
    AImage_getNumberOfPlanes(image, &planes);
    AImage_getPlaneData(image, 0, &data, &size);
    AImage_getTimestamp(image, &when);
  }
  const int measured = data ? jpeg_size(data, size) : 0;
  LOG("réglages : %d, %d, %d ; photo : %d, %d, rappels %s, contexte %d, orientation %d, même instant %d, %d plan, %dx%d", kept, refused_tag,
      refused_type, status, taken, heard(), photo_context, photo_orientation, photo_started == photo_time && photo_time == when && when > 0,
      planes, measured / 10000, measured % 10000);
  if (image) AImage_delete(image);

  status = ACameraCaptureSession_stopRepeating(session);
  for (int i = 0; i < 3000 && !(has('P') && has('Q')); i++) {
    if (AImageReader_acquireLatestImage(yuv, &image) == 0) AImage_delete(image);
    usleep(10000);
  }
  LOG("arrêt : %d, suite finie %d, prête %d, autre %d", status, has('Q'), has('P'), has('X') || has('D') || has('E'));
  heard();
  ACameraCaptureSession_close(session);
  waited('F');
  LOG("session fermée : rappels %s", heard());
  ACaptureRequest_free(stills);
  ACaptureRequest_free(repeating);
  ACaptureSessionOutputContainer_free(outputs);
  AImageReader_delete(jpeg);
  AImageReader_delete(yuv);
}

// Windows that share a stream, two of them added while the preview goes on into the first: each request has its own.
static void share(ACameraDevice* device) {
  AImageReader* reader[3];
  ANativeWindow* to[3];
  AImage* image;
  ACaptureSessionOutput* output;
  ACaptureSessionOutputContainer* outputs;
  ACameraCaptureSession* session = NULL;
  for (int i = 0; i < 3; i++) {
    AImageReader_new(640, 480, YUV_420_888, 4, &reader[i]);
    AImageReader_getWindow(reader[i], &to[i]);
  }
  ACaptureSessionSharedOutput_create(to[0], &output);
  ACaptureSessionOutputContainer_create(&outputs);
  ACaptureSessionOutputContainer_add(outputs, output);
  int status = ACameraDevice_createCaptureSession(device, outputs, &sessions, &session);
  ACaptureRequest* repeating = request(device, PREVIEW, to[0]);
  if (status == 0) status = ACameraCaptureSession_setRepeatingRequest(session, NULL, 1, &repeating, NULL);
  if ((image = next(reader[0]))) AImage_delete(image);
  // The one with the greater address first: the order they came in is not that of a set of pointers.
  const int last = to[1] < to[2] ? 1 : 2, first = 3 - last;
  int updated[2];
  ACaptureSessionSharedOutput_add(output, to[first]);
  updated[0] = ACameraCaptureSession_updateSharedOutput(session, output);
  ACaptureSessionSharedOutput_add(output, to[last]);
  updated[1] = ACameraCaptureSession_updateSharedOutput(session, output);
  ACaptureRequest* one = request(device, PREVIEW, to[last]);
  heard();
  const int taken = ACameraCaptureSession_capture(session, &photo, 1, &one, NULL);
  for (int i = 0; i < 3000 && !has('q'); i++) {
    if (AImageReader_acquireLatestImage(reader[0], &image) == 0) AImage_delete(image);
    usleep(10000);
  }
  int got[2] = {0, 0};
  if (AImageReader_acquireNextImage(reader[last], &image) == 0) got[0] = 1, AImage_delete(image);
  if (AImageReader_acquireNextImage(reader[first], &image) == 0) got[1] = 1, AImage_delete(image);
  LOG("sortie partagée : %d, %d, %d, %d ; la sienne %d, l'autre %d", status, updated[0], updated[1], taken, got[0], got[1]);
  ACameraCaptureSession_close(session);
  waited('F');
  heard();
  ACaptureRequest_free(one);
  ACaptureRequest_free(repeating);
  ACaptureSessionOutputContainer_free(outputs);
  ACaptureSessionOutput_free(output);
  for (int i = 0; i < 3; i++) AImageReader_delete(reader[i]);
}

static void* run(void* unused) {
  ACameraManager* manager = ACameraManager_create();
  ACameraIdList* ids = NULL;
  ACameraDevice* device = NULL;
  int status = ACameraManager_getCameraIdList(manager, &ids);
  LOG("liste : %d, %d caméra, « %s »", status, ids->count, ids->count ? ids->ids[0] : "");
  ACameraManager_deleteCameraIdList(ids);
  describe(manager);
  status = ACameraManager_openCamera(manager, "0", &states, &device);
  LOG("sans la permission : %d", status);
  close(creat(refused, 0600));
  for (int i = 0; i < 400 && status != 0; i++) {
    usleep(50000);
    status = ACameraManager_openCamera(manager, "0", &states, &device);
  }
  LOG("avec elle : %d", status);
  if (status != 0) return NULL;

  const ACameraManager_AvailabilityCallbacks listener = {NULL, available, unavailable};
  ACameraManager_registerAvailabilityCallback(manager, &listener);
  waited('-');
  LOG("prise : rappels %s", heard());
  take(device);
  share(device);
  status = ACameraDevice_close(device);
  waited('+');
  LOG("rendue : %d, rappels %s", status, heard());
  ACameraManager_unregisterAvailabilityCallback(manager, &listener);

  // Again, in the window.
  while (!window) usleep(10000);
  ACaptureSessionOutputContainer* outputs;
  ACameraCaptureSession* session = NULL;
  status = ACameraManager_openCamera(manager, "0", &states, &device);
  if (status == 0) {
    ACaptureSessionOutputContainer_create(&outputs);
    add_output(outputs, window);
    status = ACameraDevice_createCaptureSession(device, outputs, &sessions, &session);
    ACaptureRequest* repeating = request(device, PREVIEW, window);
    if (status == 0) status = ACameraCaptureSession_setRepeatingRequest(session, NULL, 1, &repeating, NULL);
  }
  LOG("dans la fenêtre : %d", status);
  return NULL;
}

static void window_created(ANativeActivity* activity, ANativeWindow* created) { window = created; }

__attribute__((visibility("default"))) void ANativeActivity_onCreate(ANativeActivity* activity, void* state, size_t size) {
  snprintf(refused, sizeof refused, "%s/refus", activity->internalDataPath);
  activity->callbacks->onNativeWindowCreated = window_created;
  long thread;
  pthread_create(&thread, NULL, run, NULL);
}
