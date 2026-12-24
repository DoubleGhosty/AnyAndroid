// libnativeactivity.so of the native-activity sample (ADR-014, GL3): an application without Java
// code on android.app.NativeActivity, organised as the NDK's android_native_app_glue. The main
// thread's callbacks send commands through a pipe to the application's own thread, whose looper
// (ALooper_prepare, ALooper_pollOnce) watches the pipe and the input queue. The window is cleared
// to the colour an asset gives; a finger draws a white square where it goes up. The Back key ends
// the activity (ANativeActivity_finish). For x86_64 and arm64-v8a, built by clang and lld without
// the NDK; the declarations are those of its headers.
#include <stddef.h>
#include <stdint.h>

typedef struct ANativeWindow ANativeWindow;
typedef struct AInputQueue AInputQueue;
typedef struct AInputEvent AInputEvent;
typedef struct ALooper ALooper;
typedef struct AAssetManager AAssetManager;
typedef struct AAssetDir AAssetDir;
typedef struct AAsset AAsset;
typedef struct AConfiguration AConfiguration;
typedef struct { int32_t left, top, right, bottom; } ARect;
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
  void (*onNativeWindowResized)(ANativeActivity*, ANativeWindow*);
  void (*onNativeWindowRedrawNeeded)(ANativeActivity*, ANativeWindow*);
  void (*onNativeWindowDestroyed)(ANativeActivity*, ANativeWindow*);
  void (*onInputQueueCreated)(ANativeActivity*, AInputQueue*);
  void (*onInputQueueDestroyed)(ANativeActivity*, AInputQueue*);
  void (*onContentRectChanged)(ANativeActivity*, const ARect*);
  void (*onConfigurationChanged)(ANativeActivity*);
  void (*onLowMemory)(ANativeActivity*);
} ANativeActivityCallbacks;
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
extern void ANativeActivity_finish(ANativeActivity*);
extern void ANativeActivity_setWindowFlags(ANativeActivity*, uint32_t, uint32_t);
extern void ANativeActivity_setWindowFormat(ANativeActivity*, int32_t);
extern int32_t ANativeWindow_getWidth(ANativeWindow*);
extern int32_t ANativeWindow_getHeight(ANativeWindow*);
extern int32_t ANativeWindow_getFormat(ANativeWindow*);
extern ALooper* ALooper_prepare(int);
extern int ALooper_addFd(ALooper*, int, int, int, int (*)(int, int, void*), void*);
extern int ALooper_removeFd(ALooper*, int);
extern void ALooper_wake(ALooper*);
extern int ALooper_pollOnce(int, int*, int*, void**);
extern int ALooper_pollAll(int, int*, int*, void**);
extern void AInputQueue_attachLooper(AInputQueue*, ALooper*, int, int (*)(int, int, void*), void*);
extern void AInputQueue_detachLooper(AInputQueue*);
extern int32_t AInputQueue_getEvent(AInputQueue*, AInputEvent**);
extern int32_t AInputQueue_preDispatchEvent(AInputQueue*, AInputEvent*);
extern void AInputQueue_finishEvent(AInputQueue*, AInputEvent*, int);
extern int32_t AInputEvent_getType(const AInputEvent*);
extern int32_t AInputEvent_getDeviceId(const AInputEvent*);
extern int32_t AInputEvent_getSource(const AInputEvent*);
extern int32_t AKeyEvent_getAction(const AInputEvent*);
extern int32_t AKeyEvent_getKeyCode(const AInputEvent*);
extern int32_t AMotionEvent_getAction(const AInputEvent*);
extern float AMotionEvent_getX(const AInputEvent*, size_t);
extern float AMotionEvent_getY(const AInputEvent*, size_t);
extern size_t AMotionEvent_getPointerCount(const AInputEvent*);
extern int64_t AMotionEvent_getDownTime(const AInputEvent*);
extern int64_t AMotionEvent_getEventTime(const AInputEvent*);
extern AAsset* AAssetManager_open(AAssetManager*, const char*, int);
extern AAssetDir* AAssetManager_openDir(AAssetManager*, const char*);
extern const char* AAssetDir_getNextFileName(AAssetDir*);
extern void AAssetDir_close(AAssetDir*);
extern int AAsset_read(AAsset*, void*, size_t);
extern long AAsset_seek(AAsset*, long, int);
extern long AAsset_getLength(AAsset*);
extern long AAsset_getRemainingLength(AAsset*);
extern const void* AAsset_getBuffer(AAsset*);
extern int AAsset_isAllocated(AAsset*);
extern int AAsset_openFileDescriptor(AAsset*, long*, long*);
extern void AAsset_close(AAsset*);
extern void* AInputEvent_toJava(void* env, const AInputEvent*);
extern void AInputEvent_release(const AInputEvent*);
extern const AInputEvent* AKeyEvent_fromJava(void* env, void* event);
extern const AInputEvent* AMotionEvent_fromJava(void* env, void* event);
typedef struct AChoreographer AChoreographer;
extern AChoreographer* AChoreographer_getInstance(void);
extern void AChoreographer_postFrameCallback64(AChoreographer*, void (*)(int64_t, void*), void*);
extern void AChoreographer_postFrameCallbackDelayed64(AChoreographer*, void (*)(int64_t, void*), void*, uint32_t);
typedef struct ASensorManager ASensorManager;
typedef struct ASensorEventQueue ASensorEventQueue;
extern ASensorManager* ASensorManager_getInstanceForPackage(const char*);
extern const void* ASensorManager_getDefaultSensor(ASensorManager*, int);
extern ASensorEventQueue* ASensorManager_createEventQueue(ASensorManager*, ALooper*, int, int (*)(int, int, void*), void*);
extern int ASensorManager_destroyEventQueue(ASensorManager*, ASensorEventQueue*);
extern int ASensorEventQueue_hasEvents(ASensorEventQueue*);
extern AConfiguration* AConfiguration_new(void);
extern void AConfiguration_delete(AConfiguration*);
extern void AConfiguration_fromAssetManager(AConfiguration*, AAssetManager*);
extern int32_t AConfiguration_getDensity(AConfiguration*);
extern int32_t AConfiguration_getOrientation(AConfiguration*);
extern int32_t AConfiguration_getSdkVersion(AConfiguration*);
extern int32_t AConfiguration_getScreenWidthDp(AConfiguration*);

typedef void *EGLDisplay, *EGLConfig, *EGLSurface, *EGLContext;
extern EGLDisplay eglGetDisplay(void*);
extern unsigned eglInitialize(EGLDisplay, int32_t*, int32_t*);
extern unsigned eglTerminate(EGLDisplay);
extern unsigned eglChooseConfig(EGLDisplay, const int32_t*, EGLConfig*, int32_t, int32_t*);
extern EGLSurface eglCreateWindowSurface(EGLDisplay, EGLConfig, ANativeWindow*, const int32_t*);
extern EGLContext eglCreateContext(EGLDisplay, EGLConfig, EGLContext, const int32_t*);
extern unsigned eglMakeCurrent(EGLDisplay, EGLSurface, EGLSurface, EGLContext);
extern unsigned eglSwapBuffers(EGLDisplay, EGLSurface);
extern unsigned eglDestroySurface(EGLDisplay, EGLSurface);
extern unsigned eglDestroyContext(EGLDisplay, EGLContext);
extern void glClearColor(float, float, float, float);
extern void glClear(unsigned);
extern void glEnable(unsigned);
extern void glDisable(unsigned);
extern void glScissor(int, int, int, int);
extern unsigned glGetError(void);

extern int __android_log_print(int, const char*, const char*, ...);
extern int pipe(int[2]);
extern long read(int, void*, size_t);
extern long write(int, const void*, size_t);
extern int close(int);
extern long pread(int, void*, size_t, long);
extern void* malloc(size_t);
extern void* memset(void*, int, size_t);
extern int strcmp(const char*, const char*);
extern float strtof(const char*, char**);
typedef struct { int32_t state[10]; } pthread_mutex_t;
typedef struct { int32_t state[12]; } pthread_cond_t;
extern int pthread_create(long*, const void*, void* (*)(void*), void*);
extern int pthread_join(long, void**);
extern int pthread_mutex_lock(pthread_mutex_t*);
extern int pthread_mutex_unlock(pthread_mutex_t*);
extern int pthread_cond_wait(pthread_cond_t*, pthread_mutex_t*);
extern int pthread_cond_broadcast(pthread_cond_t*);

#define LOG(...) __android_log_print(4 /* INFO */, "native-activity", __VA_ARGS__)

enum { kIdentCommand = 1, kIdentInput = 2 };
enum { kCmdInput = 'i', kCmdWindow = 'w', kCmdFocus = 'f', kCmdResume = 'r', kCmdDestroy = 'd' };

typedef struct {
  ANativeActivity* activity;
  long thread;
  int commands[2];
  pthread_mutex_t lock;
  pthread_cond_t done;
  // What the main thread asks for (pending) and what the application's thread uses.
  ANativeWindow *pending_window, *window;
  AInputQueue *pending_input, *input;
  int destroyed;
  ALooper* looper;
  float background[3];
  EGLDisplay display;
  EGLSurface surface;
  EGLContext context;
  int touch_x, touch_y;  // -1 before any
  int main_frames;
  void* env;  // the JNIEnv of the application's thread
} App;

static App* app_of(ANativeActivity* a) { return a->instance; }

static void send(App* app, char command) { write(app->commands[1], &command, 1); }

// The window or the queue changes: the callback returns once the application's thread uses the new
// one, since the old one ends with it.
static void set_window(App* app, ANativeWindow* window) {
  pthread_mutex_lock(&app->lock);
  app->pending_window = window;
  send(app, kCmdWindow);
  while (app->window != window) pthread_cond_wait(&app->done, &app->lock);
  pthread_mutex_unlock(&app->lock);
}
static void set_input(App* app, AInputQueue* queue) {
  pthread_mutex_lock(&app->lock);
  app->pending_input = queue;
  send(app, kCmdInput);
  while (app->input != queue) pthread_cond_wait(&app->done, &app->lock);
  pthread_mutex_unlock(&app->lock);
}

static void draw(App* app) {
  if (!app->window || !app->surface) return;
  glDisable(0x0C11 /* GL_SCISSOR_TEST */);
  glClearColor(app->background[0], app->background[1], app->background[2], 1.0f);
  glClear(0x4000 /* GL_COLOR_BUFFER_BIT */);
  if (app->touch_x >= 0) {
    glEnable(0x0C11);
    glScissor(app->touch_x - 100, ANativeWindow_getHeight(app->window) - app->touch_y - 100, 200, 200);
    glClearColor(1.0f, 1.0f, 1.0f, 1.0f);
    glClear(0x4000);
  }
  eglSwapBuffers(app->display, app->surface);
}

static void open_window(App* app) {
  static const int32_t wanted[] = {0x3040 /* EGL_RENDERABLE_TYPE */, 4, 0x3024 /* EGL_RED_SIZE */, 8, 0x3038};
  static const int32_t es2[] = {0x3098 /* EGL_CONTEXT_CLIENT_VERSION */, 2, 0x3038};
  EGLConfig config = 0;
  int32_t count = 0;
  app->display = eglGetDisplay(0);
  if (!eglInitialize(app->display, 0, 0)) {
    LOG("[SKIP] aucun pilote OpenGL");
    return;
  }
  eglChooseConfig(app->display, wanted, &config, 1, &count);
  app->surface = eglCreateWindowSurface(app->display, config, app->window, 0);
  app->context = eglCreateContext(app->display, config, 0, es2);
  unsigned current = eglMakeCurrent(app->display, app->surface, app->surface, app->context);
  LOG("fenêtre %dx%d, format %d, contexte courant %u, glGetError 0x%x", ANativeWindow_getWidth(app->window),
      ANativeWindow_getHeight(app->window), ANativeWindow_getFormat(app->window), current, glGetError());
  draw(app);
}

static void close_window(App* app) {
  if (!app->surface) return;
  eglMakeCurrent(app->display, 0, 0, 0);
  eglDestroySurface(app->display, app->surface);
  eglDestroyContext(app->display, app->context);
  eglTerminate(app->display);
  app->surface = 0;
  LOG("fenêtre rendue");
}

static void run_command(App* app, char command) {
  pthread_mutex_lock(&app->lock);
  if (command == kCmdWindow) {
    if (app->window) close_window(app);
    app->window = app->pending_window;
    if (app->window) open_window(app);
  } else if (command == kCmdInput) {
    if (app->input) AInputQueue_detachLooper(app->input);
    app->input = app->pending_input;
    if (app->input) AInputQueue_attachLooper(app->input, app->looper, kIdentInput, 0, app);
  } else if (command == kCmdFocus) {
    LOG("fenêtre au premier plan");
  } else if (command == kCmdDestroy) {
    app->destroyed = 1;
  }
  pthread_cond_broadcast(&app->done);
  pthread_mutex_unlock(&app->lock);
}

// The event made a Java one, then a native one again: the same content, in another object.
static int same_through_java(App* app, const AInputEvent* event) {
  int motion = AInputEvent_getType(event) == 2;
  void* java = AInputEvent_toJava(app->env, event);
  const AInputEvent* copy = !java ? 0 : motion ? AMotionEvent_fromJava(app->env, java) : AKeyEvent_fromJava(app->env, java);
  if (!copy || copy == event) return 0;
  int same = AInputEvent_getType(copy) == AInputEvent_getType(event) &&
             AInputEvent_getSource(copy) == AInputEvent_getSource(event) &&
             AInputEvent_getDeviceId(copy) == AInputEvent_getDeviceId(event);
  if (motion) {
    same = same && AMotionEvent_getAction(copy) == AMotionEvent_getAction(event) &&
           AMotionEvent_getX(copy, 0) == AMotionEvent_getX(event, 0) &&
           AMotionEvent_getY(copy, 0) == AMotionEvent_getY(event, 0) &&
           AMotionEvent_getEventTime(copy) == AMotionEvent_getEventTime(event);
  } else {
    same = same && AKeyEvent_getAction(copy) == AKeyEvent_getAction(event) &&
           AKeyEvent_getKeyCode(copy) == AKeyEvent_getKeyCode(event);
  }
  AInputEvent_release(copy);
  return same;
}

static void read_input(App* app) {
  AInputEvent* event = 0;
  while (app->input && AInputQueue_getEvent(app->input, &event) >= 0) {
    if (AInputQueue_preDispatchEvent(app->input, event)) continue;
    int handled = 0;
    if (AInputEvent_getType(event) == 2 /* MOTION */) {
      handled = 1;
      if ((AMotionEvent_getAction(event) & 0xff) == 1 /* UP */) {
        app->touch_x = (int)AMotionEvent_getX(event, 0);
        app->touch_y = (int)AMotionEvent_getY(event, 0);
        LOG("doigt levé en %d,%d, %d pointeur, après l'appui %d", app->touch_x, app->touch_y,
            (int)AMotionEvent_getPointerCount(event), AMotionEvent_getEventTime(event) >= AMotionEvent_getDownTime(event));
        LOG("mouvement passé par Java : identique %d", same_through_java(app, event));
        draw(app);
      }
    } else if (AKeyEvent_getKeyCode(event) == 4 /* BACK */) {
      handled = 1;
      if (AKeyEvent_getAction(event) == 1 /* UP */) {
        LOG("touche passée par Java : identique %d", same_through_java(app, event));
        LOG("touche Retour : fin demandée");
        ANativeActivity_finish(app->activity);
      }
    }
    AInputQueue_finishEvent(app->input, event, handled);
  }
}

static void read_assets(App* app) {
  AAsset* asset = AAssetManager_open(app->activity->assetManager, "fond.txt", 2 /* STREAMING */);
  char text[64] = "";
  int n = asset ? AAsset_read(asset, text, 4) : 0;
  long rest = asset ? AAsset_getRemainingLength(asset) : 0, start = asset ? AAsset_seek(asset, 0, 0) : -1;
  int all = asset ? AAsset_read(asset, text, sizeof text - 1) : 0;
  char* at = text;
  for (int i = 0; i < 3; ++i) app->background[i] = strtof(at, &at);
  int files = 0, known = 0;
  AAssetDir* dir = AAssetManager_openDir(app->activity->assetManager, "nuances");
  for (const char* name; (name = AAssetDir_getNextFileName(dir)) != 0; ++files) {
    known += !strcmp(name, "a.txt") || !strcmp(name, "b.wav");
  }
  AAssetDir_close(dir);
  LOG("fond.txt : %ld octets, %d lus puis reste %ld, retour %ld, relu %d ; nuances : %d fichiers dont %d connus ; absent %d",
      asset ? AAsset_getLength(asset) : -1, n, rest, start, all, files, known,
      AAssetManager_open(app->activity->assetManager, "absent.txt", 0) == 0);
  // A compressed asset has no descriptor; a stored one (a media file) is a part of the APK.
  long from = -1, length = -1;
  int none = asset ? AAsset_openFileDescriptor(asset, &from, &length) : 0;
  if (asset) AAsset_close(asset);
  AAsset* stored = AAssetManager_open(app->activity->assetManager, "nuances/b.wav", 0);
  int fd = stored ? AAsset_openFileDescriptor(stored, &from, &length) : -1;
  char part[8] = "";
  long got = fd >= 0 && length == 4 ? pread(fd, part, 4, from) : -1;
  LOG("descripteur : compressé %d, stocké %d, %ld octets « %s », tampon %d, alloué %d", none, fd >= 0, got, part,
      stored && *(const char*)AAsset_getBuffer(stored) == 'b', stored ? AAsset_isAllocated(stored) : -1);
  if (fd >= 0) close(fd);
  if (stored) AAsset_close(stored);
}

static int count_byte(int fd, int events, void* data) {
  char byte;
  *(int*)data += read(fd, &byte, 1) == 1 && events == 1 /* INPUT */;
  return 1;
}

// The looper alone: nothing to wait for, a descriptor with a callback, a wake.
static void check_looper(ALooper* looper) {
  int ends[2], called = 0;
  int nothing = ALooper_pollOnce(0, 0, 0, 0), bounded = ALooper_pollAll(20, 0, 0, 0);
  pipe(ends);
  int added = ALooper_addFd(looper, ends[0], 0, 1 /* INPUT */, count_byte, &called);
  write(ends[1], "x", 1);
  int callback = ALooper_pollOnce(1000, 0, 0, 0);
  ALooper_wake(looper);
  int woken = ALooper_pollOnce(1000, 0, 0, 0);
  int removed = ALooper_removeFd(looper, ends[0]);
  write(ends[1], "x", 1);
  LOG("boucle : rien %d, bornée %d, ajout %d, rappel %d (%d appel), réveil %d, retrait %d puis %d (%d appel)", nothing, bounded,
      added, callback, called, woken, removed, ALooper_pollOnce(20, 0, 0, 0), called);
  close(ends[0]);
  close(ends[1]);
}

// What the NDK's native-activity sample asks for; a PC has no accelerometer.
static void check_sensors(ALooper* looper) {
  ASensorManager* manager = ASensorManager_getInstanceForPackage("com.anyandroid.samples.nativeactivity");
  const void* accelerometer = ASensorManager_getDefaultSensor(manager, 1 /* ACCELEROMETER */);
  ASensorEventQueue* queue = ASensorManager_createEventQueue(manager, looper, 3, 0, 0);
  int events = ASensorEventQueue_hasEvents(queue), end = ASensorManager_destroyEventQueue(manager, queue);
  LOG("capteurs : accéléromètre %d, file %d, événements %d, fin %d", accelerometer != 0, queue != 0, events, end);
}

// Ten frames at the display's rhythm on this thread, which has only a native looper.
typedef struct {
  AChoreographer* choreographer;
  int count, regular;
  int64_t last;
} Rhythm;
static void on_frame(int64_t time, void* data) {
  Rhythm* r = data;
  if (r->count++) r->regular += time > r->last && (time - r->last) % 16666667 == 0;
  r->last = time;
  if (r->count < 10) AChoreographer_postFrameCallback64(r->choreographer, on_frame, r);
}
static void check_choreographer(void) {
  Rhythm rhythm = {AChoreographer_getInstance(), 0, 0, 0};
  int calls = 0;
  AChoreographer_postFrameCallback64(rhythm.choreographer, on_frame, &rhythm);
  while (rhythm.count < 10 && ALooper_pollOnce(1000, 0, 0, 0) == -2 /* CALLBACK */) ++calls;
  LOG("cadence : %d images, %d écarts réguliers, %d rappels", rhythm.count, rhythm.regular, calls);
}
// The same on the main thread, whose looper is Java's.
static void on_main_frame(int64_t time, void* data) {
  *(int*)data += time > 0;
}

static void* android_main(void* arg) {
  App* app = arg;
  void* vm = app->activity->vm;
  int (**invoke)(void*, void**, void*) = *(void**)vm;  // JNIInvokeInterface
  invoke[4](vm, &app->env, 0);                         // AttachCurrentThread
  AConfiguration* config = AConfiguration_new();
  AConfiguration_fromAssetManager(config, app->activity->assetManager);
  LOG("configuration : %d ppp, orientation %d, largeur %d dp, API %d (activité : %d)", AConfiguration_getDensity(config),
      AConfiguration_getOrientation(config), AConfiguration_getScreenWidthDp(config), AConfiguration_getSdkVersion(config),
      app->activity->sdkVersion);
  AConfiguration_delete(config);
  read_assets(app);
  app->looper = ALooper_prepare(1 /* ALOOPER_PREPARE_ALLOW_NON_CALLBACKS */);
  check_looper(app->looper);
  check_sensors(app->looper);
  check_choreographer();
  ALooper_addFd(app->looper, app->commands[0], kIdentCommand, 1 /* INPUT */, 0, app);
  while (!app->destroyed) {
    void* data = 0;
    int ident = ALooper_pollOnce(-1, 0, 0, &data);
    if (ident == kIdentCommand) {
      char command = 0;
      if (read(app->commands[0], &command, 1) == 1) run_command(data, command);
    } else if (ident == kIdentInput) {
      read_input(data);
    }
  }
  invoke[5](vm, 0, 0);  // DetachCurrentThread
  LOG("fin du fil de l'application");
  return 0;
}

static void on_resume(ANativeActivity* a) { send(app_of(a), kCmdResume); }
static void on_focus(ANativeActivity* a, int focused) {
  if (focused) send(app_of(a), kCmdFocus);
}
static void on_window(ANativeActivity* a, ANativeWindow* w) { set_window(app_of(a), w); }
// Android calls it for the first surfaceChanged too: its sizes are recorded only there.
static void on_window_resized(ANativeActivity* a, ANativeWindow* w) {
  LOG("taille de la fenêtre : %dx%d, la même fenêtre %d", ANativeWindow_getWidth(w), ANativeWindow_getHeight(w),
      w == app_of(a)->window);
}
static void on_window_destroyed(ANativeActivity* a, ANativeWindow* w) {
  (void)w;
  set_window(app_of(a), 0);
}
static void on_input(ANativeActivity* a, AInputQueue* q) { set_input(app_of(a), q); }
static void on_input_destroyed(ANativeActivity* a, AInputQueue* q) {
  (void)q;
  set_input(app_of(a), 0);
}
static void* on_save(ANativeActivity* a, size_t* size) {
  int* state = malloc(2 * sizeof(int));
  state[0] = app_of(a)->touch_x, state[1] = app_of(a)->touch_y;
  *size = 2 * sizeof(int);
  return state;
}
static void on_destroy(ANativeActivity* a) {
  App* app = app_of(a);
  send(app, kCmdDestroy);
  pthread_join(app->thread, 0);
  close(app->commands[0]);
  close(app->commands[1]);
  LOG("activité détruite, images du fil principal : %d", app->main_frames);
}

void ANativeActivity_onCreate(ANativeActivity* activity, void* saved, size_t saved_size) {
  App* app = malloc(sizeof(App));
  memset(app, 0, sizeof(App));
  app->activity = activity;
  app->touch_x = app->touch_y = -1;
  if (saved && saved_size == 2 * sizeof(int)) app->touch_x = ((int*)saved)[0], app->touch_y = ((int*)saved)[1];
  activity->instance = app;
  activity->callbacks->onResume = on_resume;
  activity->callbacks->onSaveInstanceState = on_save;
  activity->callbacks->onWindowFocusChanged = on_focus;
  activity->callbacks->onNativeWindowCreated = on_window;
  activity->callbacks->onNativeWindowResized = on_window_resized;
  activity->callbacks->onNativeWindowDestroyed = on_window_destroyed;
  activity->callbacks->onInputQueueCreated = on_input;
  activity->callbacks->onInputQueueDestroyed = on_input_destroyed;
  activity->callbacks->onDestroy = on_destroy;
  LOG("ANativeActivity_onCreate : état %d octets, carré en %d,%d, dossiers donnés %d, données %s", (int)saved_size, app->touch_x,
      app->touch_y, activity->externalDataPath && activity->obbPath, activity->internalDataPath);
  ANativeActivity_setWindowFlags(activity, 0x80 /* FLAG_KEEP_SCREEN_ON */, 0);
  ANativeActivity_setWindowFormat(activity, 1 /* RGBA_8888; the activity asks for RGB_565 */);
  AChoreographer_postFrameCallback64(AChoreographer_getInstance(), on_main_frame, &app->main_frames);
  AChoreographer_postFrameCallbackDelayed64(AChoreographer_getInstance(), on_main_frame, &app->main_frames, 30);
  pipe(app->commands);
  pthread_create(&app->thread, 0, android_main, app);
}
