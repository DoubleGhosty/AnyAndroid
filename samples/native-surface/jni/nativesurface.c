// libnativesurface.so of the native-surface sample: android/surface_control.h of the NDK, built by clang and lld without
// it. draw() fills the window in white and puts layers of its own over it, each with its place, its part of a picture,
// its turn, its color or its order; then it changes their buffers, and logs what it is called back with. change() adds to a
// transaction that Java code made.
#include <stddef.h>
#include <stdint.h>

typedef const void* const* JNIEnv;  // a pointer to the function table
typedef void* jobject;
typedef struct ANativeWindow ANativeWindow;
typedef struct AHardwareBuffer AHardwareBuffer;
typedef struct ASurfaceControl ASurfaceControl;
typedef struct ASurfaceTransaction ASurfaceTransaction;
typedef struct ASurfaceTransactionStats ASurfaceTransactionStats;
typedef struct { int32_t left, top, right, bottom; } ARect;
typedef struct { int32_t width, height, stride, format; void* bits; uint32_t reserved[6]; } ANativeWindow_Buffer;
typedef struct { uint32_t width, height, layers, format; uint64_t usage; uint32_t stride, rfu0; uint64_t rfu1; } AHardwareBuffer_Desc;
typedef void (*OnTransaction)(void*, ASurfaceTransactionStats*);
typedef void (*OnRelease)(void*, int);

extern int __android_log_print(int, const char*, const char*, ...);
extern int usleep(unsigned);
extern long pthread_self(void);
extern ANativeWindow* ANativeWindow_fromSurface(JNIEnv*, jobject);
extern void ANativeWindow_release(ANativeWindow*);
extern int32_t ANativeWindow_setBuffersGeometry(ANativeWindow*, int32_t, int32_t, int32_t);
extern int32_t ANativeWindow_lock(ANativeWindow*, ANativeWindow_Buffer*, ARect*), ANativeWindow_unlockAndPost(ANativeWindow*);
extern int AHardwareBuffer_allocate(const AHardwareBuffer_Desc*, AHardwareBuffer**);
extern void AHardwareBuffer_release(AHardwareBuffer*), AHardwareBuffer_describe(const AHardwareBuffer*, AHardwareBuffer_Desc*);
extern int AHardwareBuffer_lock(AHardwareBuffer*, uint64_t, int32_t, const ARect*, void**), AHardwareBuffer_unlock(AHardwareBuffer*, int32_t*);
extern AHardwareBuffer* AHardwareBuffer_fromHardwareBuffer(JNIEnv*, jobject);
extern ASurfaceControl *ASurfaceControl_createFromWindow(ANativeWindow*, const char*), *ASurfaceControl_create(ASurfaceControl*, const char*),
    *ASurfaceControl_fromJava(JNIEnv*, jobject);
extern void ASurfaceControl_acquire(ASurfaceControl*), ASurfaceControl_release(ASurfaceControl*);
extern ASurfaceTransaction *ASurfaceTransaction_create(void), *ASurfaceTransaction_fromJava(JNIEnv*, jobject);
extern void ASurfaceTransaction_delete(ASurfaceTransaction*), ASurfaceTransaction_apply(ASurfaceTransaction*);
extern void ASurfaceTransaction_setOnComplete(ASurfaceTransaction*, void*, OnTransaction),
    ASurfaceTransaction_setOnCommit(ASurfaceTransaction*, void*, OnTransaction),
    ASurfaceTransaction_reparent(ASurfaceTransaction*, ASurfaceControl*, ASurfaceControl*),
    ASurfaceTransaction_setVisibility(ASurfaceTransaction*, ASurfaceControl*, int8_t),
    ASurfaceTransaction_setZOrder(ASurfaceTransaction*, ASurfaceControl*, int32_t),
    ASurfaceTransaction_setBuffer(ASurfaceTransaction*, ASurfaceControl*, AHardwareBuffer*, int),
    ASurfaceTransaction_setBufferWithRelease(ASurfaceTransaction*, ASurfaceControl*, AHardwareBuffer*, int, void*, OnRelease),
    ASurfaceTransaction_setColor(ASurfaceTransaction*, ASurfaceControl*, float, float, float, float, int32_t),
    ASurfaceTransaction_setGeometry(ASurfaceTransaction*, ASurfaceControl*, const ARect*, const ARect*, int32_t),
    ASurfaceTransaction_setCrop(ASurfaceTransaction*, ASurfaceControl*, const ARect*),
    ASurfaceTransaction_setPosition(ASurfaceTransaction*, ASurfaceControl*, int32_t, int32_t),
    ASurfaceTransaction_setScale(ASurfaceTransaction*, ASurfaceControl*, float, float),
    ASurfaceTransaction_setBufferTransform(ASurfaceTransaction*, ASurfaceControl*, int32_t),
    ASurfaceTransaction_setBufferTransparency(ASurfaceTransaction*, ASurfaceControl*, int8_t),
    ASurfaceTransaction_setBufferAlpha(ASurfaceTransaction*, ASurfaceControl*, float),
    ASurfaceTransaction_setDamageRegion(ASurfaceTransaction*, ASurfaceControl*, const ARect*, uint32_t),
    ASurfaceTransaction_setFrameRate(ASurfaceTransaction*, ASurfaceControl*, float, int8_t);
extern int64_t ASurfaceTransactionStats_getLatchTime(ASurfaceTransactionStats*),
    ASurfaceTransactionStats_getAcquireTime(ASurfaceTransactionStats*, ASurfaceControl*);
extern int ASurfaceTransactionStats_getPresentFenceFd(ASurfaceTransactionStats*),
    ASurfaceTransactionStats_getPreviousReleaseFenceFd(ASurfaceTransactionStats*, ASurfaceControl*);
extern void ASurfaceTransactionStats_getASurfaceControls(ASurfaceTransactionStats*, ASurfaceControl***, size_t*),
    ASurfaceTransactionStats_releaseASurfaceControls(ASurfaceControl**);

typedef void *EGLDisplay, *EGLConfig, *EGLSurface, *EGLContext, *EGLImage;
typedef EGLImage CreateImage(EGLDisplay, EGLContext, unsigned, void*, const int32_t*);
typedef unsigned DestroyImage(EGLDisplay, EGLImage);
typedef void ImageTarget(unsigned, EGLImage);
extern EGLDisplay eglGetDisplay(void*);
extern unsigned eglInitialize(EGLDisplay, int32_t*, int32_t*), eglChooseConfig(EGLDisplay, const int32_t*, EGLConfig*, int32_t, int32_t*),
    eglMakeCurrent(EGLDisplay, EGLSurface, EGLSurface, EGLContext), eglDestroyContext(EGLDisplay, EGLContext),
    eglDestroySurface(EGLDisplay, EGLSurface);
extern EGLContext eglCreateContext(EGLDisplay, EGLConfig, EGLContext, const int32_t*);
extern EGLSurface eglCreatePbufferSurface(EGLDisplay, EGLConfig, const int32_t*);
extern void *eglGetProcAddress(const char*), *eglGetNativeClientBufferANDROID(const AHardwareBuffer*);
extern void glGenTextures(int, unsigned*), glDeleteTextures(int, const unsigned*), glBindTexture(unsigned, unsigned),
    glGenFramebuffers(int, unsigned*), glDeleteFramebuffers(int, const unsigned*), glBindFramebuffer(unsigned, unsigned),
    glFramebufferTexture2D(unsigned, unsigned, unsigned, unsigned, int), glEnable(unsigned), glDisable(unsigned),
    glScissor(int, int, int, int), glClearColor(float, float, float, float), glClear(unsigned), glFlush(void);
extern unsigned glCheckFramebufferStatus(unsigned);

#define LOG(...) __android_log_print(4, "native-surface", __VA_ARGS__)
#define GET(v) __atomic_load_n(&(v), __ATOMIC_SEQ_CST)
#define ADD(v) __atomic_add_fetch(&(v), 1, __ATOMIC_SEQ_CST)
#define WAIT(c) for (int left = 5000; !(c) && left; --left) usleep(1000)
enum { RGBA_8888 = 1, HIDE = 0, SHOW = 1, OPAQUE = 2, FLIP_H = 1, ROT_90 = 4 };
enum { RED = 0xFF0000FFu, GREEN = 0xFF00FF00u, BLUE = 0xFFFF0000u, YELLOW = 0xFF00FFFFu, WHITE = 0xFFFFFFFFu, BLACK = 0xFF000000u,
       MAGENTA = 0xFFFF00FFu, CYAN = 0xFFFFFF00u };  // the bytes R, G, B, A

// Four colors, a quarter each: top left, top right, bottom left, bottom right.
static void paint(AHardwareBuffer* b, uint32_t tl, uint32_t tr, uint32_t bl, uint32_t br) {
  AHardwareBuffer_Desc d;
  uint32_t* pixels = 0;
  AHardwareBuffer_describe(b, &d);
  if (AHardwareBuffer_lock(b, 0x30 /* CPU_WRITE_OFTEN */, -1, 0, (void**)&pixels)) return;
  for (uint32_t y = 0; y < d.height; ++y) {
    for (uint32_t x = 0; x < d.width; ++x) {
      pixels[y * d.stride + x] = y < d.height / 2 ? (x < d.width / 2 ? tl : tr) : (x < d.width / 2 ? bl : br);
    }
  }
  AHardwareBuffer_unlock(b, 0);
}
static AHardwareBuffer* buffer(uint32_t width, uint32_t height, uint32_t tl, uint32_t tr, uint32_t bl, uint32_t br) {
  const AHardwareBuffer_Desc d = {width, height, 1, RGBA_8888, 0x33 | 0x100 | 0x800, 0, 0, 0};  // CPU, sampled, composer overlay
  AHardwareBuffer* b = 0;
  if (AHardwareBuffer_allocate(&d, &b) == 0) paint(b, tl, tr, bl, br);
  return b;
}
static AHardwareBuffer* plain(uint32_t color) { return buffer(8, 8, color, color, color, color); }

// The same by the graphics card, as an engine that presents its images itself: cyan, then magenta on the right half.
static int render(AHardwareBuffer* b) {
  const int32_t wanted[] = {0x3033, 1, 0x3040, 4, 0x3038}, version[] = {0x3098, 2, 0x3038}, size[] = {0x3057, 8, 0x3056, 8, 0x3038};
  const EGLDisplay display = eglGetDisplay(0);
  EGLConfig config = 0;
  int32_t n = 0;
  if (!display || !eglInitialize(display, 0, 0) || !eglChooseConfig(display, wanted, &config, 1, &n) || n != 1) return 0;
  const EGLContext context = eglCreateContext(display, config, 0, version);
  const EGLSurface surface = eglCreatePbufferSurface(display, config, size);
  if (!context || !surface || !eglMakeCurrent(display, surface, surface, context)) return 0;
  CreateImage* create = (CreateImage*)eglGetProcAddress("eglCreateImageKHR");
  DestroyImage* destroy = (DestroyImage*)eglGetProcAddress("eglDestroyImageKHR");
  ImageTarget* target = (ImageTarget*)eglGetProcAddress("glEGLImageTargetTexture2DOES");
  const EGLImage image = create(display, 0, 0x3140 /* EGL_NATIVE_BUFFER_ANDROID */, eglGetNativeClientBufferANDROID(b), 0);
  unsigned texture = 0, framebuffer = 0;
  glGenTextures(1, &texture);
  glBindTexture(0x0DE1, texture);
  target(0x0DE1, image);
  glGenFramebuffers(1, &framebuffer);
  glBindFramebuffer(0x8D40, framebuffer);
  glFramebufferTexture2D(0x8D40, 0x8CE0, 0x0DE1, texture, 0);
  const int complete = glCheckFramebufferStatus(0x8D40) == 0x8CD5;
  glClearColor(0, 1, 1, 1);
  glClear(0x4000);
  glEnable(0x0C11 /* GL_SCISSOR_TEST */);
  glScissor(32, 0, 32, 32);
  glClearColor(1, 0, 1, 1);
  glClear(0x4000);
  glDisable(0x0C11);
  glFlush();
  glDeleteFramebuffers(1, &framebuffer);
  glDeleteTextures(1, &texture);
  destroy(display, image);
  eglMakeCurrent(display, 0, 0, 0);
  eglDestroySurface(display, surface);
  eglDestroyContext(display, context);
  return complete;
}

static ASurfaceControl* moving;  // whose buffers change
static long caller;
static int committed, completed, released, commit_first = 1, apart = 1;

static void describe(const char* what, ASurfaceTransactionStats* stats) {
  ASurfaceControl** list = 0;
  size_t count = 0;
  ASurfaceTransactionStats_getASurfaceControls(stats, &list, &count);
  int found = 0;
  for (size_t i = 0; i < count; ++i) found += list[i] == moving;
  ASurfaceTransactionStats_releaseASurfaceControls(list);
  LOG("%s : %d couches, la nôtre %d fois, heure %d, tampon prêt %lld", what, (int)count, found,
      ASurfaceTransactionStats_getLatchTime(stats) > 0, (long long)ASurfaceTransactionStats_getAcquireTime(stats, moving));
}
static void on_commit(void* context, ASurfaceTransactionStats* stats) {
  if (context) describe("transaction appliquée", stats);
  __atomic_and_fetch(&apart, pthread_self() != caller, __ATOMIC_SEQ_CST);
  ADD(committed);
}
static void on_complete(void* context, ASurfaceTransactionStats* stats) {
  if (context) {
    describe("transaction affichée", stats);
    LOG("descripteurs : %d, %d", ASurfaceTransactionStats_getPresentFenceFd(stats),
        ASurfaceTransactionStats_getPreviousReleaseFenceFd(stats, moving));
  }
  __atomic_and_fetch(&commit_first, GET(committed) > GET(completed), __ATOMIC_SEQ_CST);
  ADD(completed);
}
static void on_release(void* context, int fence) {
  ADD(released);
  LOG("tampon %d rendu, descripteur %d", (int)(intptr_t)context, fence);
}

// A layer of the window with a buffer, 5 or more times enlarged at a place of its own; the transaction keeps the buffer.
static ASurfaceControl* layer(ASurfaceTransaction* t, ASurfaceControl* c, AHardwareBuffer* b, int x, int y, float scale) {
  ASurfaceTransaction_setBuffer(t, c, b, -1);
  ASurfaceTransaction_setPosition(t, c, x, y);
  ASurfaceTransaction_setScale(t, c, scale, scale);
  AHardwareBuffer_release(b);
  return c;
}

void Java_com_anyandroid_samples_nativesurface_MainActivity_draw(JNIEnv* env, jobject cls, jobject surface) {
  caller = pthread_self();
  ANativeWindow* w = ANativeWindow_fromSurface(env, surface);
  ANativeWindow_setBuffersGeometry(w, 0, 0, RGBA_8888);
  ANativeWindow_Buffer out;
  if (ANativeWindow_lock(w, &out, 0) == 0) {
    for (int y = 0; y < out.height; ++y) {
      for (int x = 0; x < out.width; ++x) ((uint32_t*)out.bits)[y * out.stride + x] = WHITE;
    }
    ANativeWindow_unlockAndPost(w);
  }

  ASurfaceTransaction* t = ASurfaceTransaction_create();
  ASurfaceControl* all[16];
  int n = 0;
#define NEW(name) (all[n++] = ASurfaceControl_createFromWindow(w, name))
  AHardwareBuffer* picture = buffer(64, 32, RED, GREEN, BLUE, YELLOW);
  const ARect whole = {0, 0, 64, 32};

  // The whole picture over a rectangle, its right half over another one, and turned a quarter clockwise.
  moving = NEW("moving");
  ASurfaceTransaction_setBufferWithRelease(t, moving, picture, -1, (void*)1, on_release);
  const ARect there = {100, 200, 420, 360};
  ASurfaceTransaction_setGeometry(t, moving, &whole, &there, 0);
  ASurfaceTransaction_setDamageRegion(t, moving, &whole, 1);
  ASurfaceTransaction_setFrameRate(t, moving, 60, 0);
  ASurfaceControl* half = NEW("half");
  ASurfaceTransaction_setBuffer(t, half, picture, -1);
  const ARect right = {32, 0, 64, 32}, beside = {500, 200, 820, 360};
  ASurfaceTransaction_setGeometry(t, half, &right, &beside, 0);
  ASurfaceControl* turned = NEW("turned");
  ASurfaceTransaction_setBuffer(t, turned, picture, -1);
  const ARect upright = {100, 500, 260, 820};
  ASurfaceTransaction_setGeometry(t, turned, &whole, &upright, ROT_90);

  // A quarter of it, by the crop of the layer.
  ASurfaceControl* cropped = NEW("cropped");
  ASurfaceTransaction_setBuffer(t, cropped, picture, -1);
  ASurfaceTransaction_setPosition(t, cropped, 500, 500);
  ASurfaceTransaction_setScale(t, cropped, 5, 5);
  const ARect quarter = {0, 0, 32, 16};
  ASurfaceTransaction_setCrop(t, cropped, &quarter);

  // A color without a buffer, and a half transparent layer under it in the tree, over it on the screen.
  ASurfaceControl* blue = NEW("blue");
  const ARect size = {0, 0, 400, 300};
  ASurfaceTransaction_setCrop(t, blue, &size);
  ASurfaceTransaction_setPosition(t, blue, 100, 1000);
  ASurfaceTransaction_setColor(t, blue, 0, 0, 1, 1, 0);
  ASurfaceControl* child = all[n++] = ASurfaceControl_create(blue, "child");
  ASurfaceTransaction_setBufferAlpha(t, layer(t, child, plain(WHITE), 50, 50, 10), 0.5f);

  // The order of the layers, not that of their creation; one that is hidden.
  ASurfaceTransaction_setZOrder(t, layer(t, NEW("above"), plain(MAGENTA), 600, 1000, 20), 2);
  ASurfaceTransaction_setZOrder(t, layer(t, NEW("below"), plain(GREEN), 680, 1080, 20), 1);
  ASurfaceControl* hidden = layer(t, NEW("hidden"), plain(BLACK), 0, 0, 500);
  ASurfaceTransaction_setZOrder(t, hidden, 9);
  ASurfaceTransaction_setVisibility(t, hidden, HIDE);
  // Without its alpha, which says that nothing of it shows.
  ASurfaceTransaction_setBufferTransparency(t, layer(t, NEW("opaque"), plain(RED & 0xFFFFFF), 900, 1000, 10), OPAQUE);
  // What the graphics card drew; without one, what it would have.
  AHardwareBuffer* rendered = buffer(64, 32, CYAN, MAGENTA, CYAN, MAGENTA);
  if (!render(rendered)) LOG("pas de pilote OpenGL");
  layer(t, NEW("rendered"), rendered, 100, 1700, 5);
  // Two that go: out of the tree, and by losing its buffer.
  ASurfaceControl* leaving = layer(t, NEW("leaving"), plain(BLACK), 100, 1500, 10);
  ASurfaceControl* emptied = NEW("emptied");
  AHardwareBuffer* last = plain(BLACK);
  ASurfaceTransaction_setBufferWithRelease(t, emptied, last, -1, (void*)9, on_release);
  ASurfaceTransaction_setPosition(t, emptied, 300, 1500);
  ASurfaceTransaction_setScale(t, emptied, 10, 10);

  ASurfaceTransaction_setOnCommit(t, t, on_commit);
  ASurfaceTransaction_setOnComplete(t, t, on_complete);
  ASurfaceTransaction_apply(t);
  WAIT(GET(completed) == 1);
  LOG("première image : %d appliquée, %d affichée, %d tampon rendu", GET(committed), GET(completed), GET(released));

  // The same transaction again, empty: three more pictures, each once the one before shows; the last is the first.
  for (int i = 2; i <= 4; ++i) {
    AHardwareBuffer* next = i == 4 ? picture : buffer(64, 32, BLACK, BLACK, BLACK, BLACK);
    ASurfaceTransaction_setBufferWithRelease(t, moving, next, -1, (void*)(intptr_t)i, on_release);
    if (i == 3) {  // the one it takes the place of in the transaction is given back unseen
      ASurfaceTransaction_setBufferWithRelease(t, moving, picture, -1, (void*)33, on_release);
    }
    ASurfaceTransaction_setOnCommit(t, 0, on_commit);
    ASurfaceTransaction_setOnComplete(t, 0, on_complete);
    ASurfaceTransaction_apply(t);
    WAIT(GET(completed) == i);
    if (i != 4) AHardwareBuffer_release(next);
  }
  WAIT(GET(released) == 4);
  LOG("images suivantes : %d affichées, %d tampons rendus, dans l'ordre %d, autre fil %d", GET(completed), GET(released), GET(commit_first),
      GET(apart));

  ASurfaceTransaction_reparent(t, leaving, 0);
  ASurfaceTransaction_setBuffer(t, emptied, 0, -1);
  ASurfaceTransaction_setOnComplete(t, 0, on_complete);
  ASurfaceTransaction_apply(t);
  WAIT(GET(completed) == 5 && GET(released) == 5);
  LOG("couches retirées : %d tampons rendus", GET(released));
  ASurfaceTransaction_delete(t);
  // Released: they stay on the screen, under the window.
  while (n) ASurfaceControl_release(all[--n]);
  AHardwareBuffer_release(picture);
  AHardwareBuffer_release(last);
  ANativeWindow_release(w);
}

void Java_com_anyandroid_samples_nativesurface_MainActivity_fill(JNIEnv* env, jobject cls, jobject hardware_buffer) {
  paint(AHardwareBuffer_fromHardwareBuffer(env, hardware_buffer), RED, GREEN, BLUE, YELLOW);
}

// The layer and the transaction of Java code: its picture is mirrored.
void Java_com_anyandroid_samples_nativesurface_MainActivity_change(JNIEnv* env, jobject cls, jobject control, jobject transaction) {
  ASurfaceControl *c = ASurfaceControl_fromJava(env, control), *again = ASurfaceControl_fromJava(env, control);
  LOG("SurfaceControl de Java : même pointeur %d", c == again);
  ASurfaceTransaction_setBufferTransform(ASurfaceTransaction_fromJava(env, transaction), c, FLIP_H);
  ASurfaceControl_release(again);
  ASurfaceControl_release(c);
}
