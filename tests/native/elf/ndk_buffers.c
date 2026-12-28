// AHardwareBuffer, AImageReader and the EGLImage of a buffer as an application's library uses them (test_native_buffers.cpp),
// on x86_64 and on arm64. The API is declared here from android/hardware_buffer.h, media/NdkImageReader.h,
// media/NdkImage.h and the Khronos headers (android-17.0.0_r1). Each function returns 0, or the line of the first check
// that failed; `drawn` returns -1 without an OpenGL driver.
#include <stddef.h>
#include <stdint.h>

#define CHECK(c) do { if (!(c)) return __LINE__; } while (0)
#define GET(v) __atomic_load_n(&(v), __ATOMIC_SEQ_CST)
#define SET(v, x) __atomic_store_n(&(v), x, __ATOMIC_SEQ_CST)
#define WAIT(c) do { int left = 5000; while (!(c) && --left) usleep(1000); CHECK(c); } while (0)

extern int usleep(unsigned);
extern long pthread_self(void);

typedef struct AHardwareBuffer AHardwareBuffer;
typedef struct { uint32_t width, height, layers, format; uint64_t usage; uint32_t stride, rfu0; uint64_t rfu1; } Desc;
typedef struct { void* data; uint32_t pixelStride, rowStride; } Plane;
typedef struct { uint32_t planeCount; Plane planes[4]; } Planes;
typedef struct { int32_t left, top, right, bottom; } Rect;
extern int AHardwareBuffer_allocate(const Desc*, AHardwareBuffer**), AHardwareBuffer_unlock(AHardwareBuffer*, int32_t*),
    AHardwareBuffer_lock(AHardwareBuffer*, uint64_t, int32_t, const Rect*, void**), AHardwareBuffer_isSupported(const Desc*),
    AHardwareBuffer_lockPlanes(AHardwareBuffer*, uint64_t, int32_t, const Rect*, Planes*),
    AHardwareBuffer_lockAndGetInfo(AHardwareBuffer*, uint64_t, int32_t, const Rect*, void**, int32_t*, int32_t*),
    AHardwareBuffer_getId(const AHardwareBuffer*, uint64_t*);
extern void AHardwareBuffer_acquire(AHardwareBuffer*), AHardwareBuffer_release(AHardwareBuffer*),
    AHardwareBuffer_describe(const AHardwareBuffer*, Desc*);

enum { RGBA = 1, RGBX = 2, RGB565 = 4, BLOB = 0x21, PRIVATE = 0x22, YUV = 0x23, D24 = 0x31 };
enum { CPU_READ = 3, CPU_WRITE = 0x30, SAMPLED = 0x100, COLOR_OUTPUT = 0x200 };
#define BAD_VALUE (-22)

static Desc desc(uint32_t width, uint32_t height, uint32_t format, uint64_t usage) {
  Desc d = {width, height, 1, format, usage, 0, 0, 0};
  return d;
}

int buffers(void) {
  Desc d = desc(5, 3, RGBA, CPU_READ | CPU_WRITE | SAMPLED), out;
  AHardwareBuffer *b = 0, *other = 0;
  CHECK(AHardwareBuffer_isSupported(&d) == 1);
  CHECK(AHardwareBuffer_allocate(&d, &b) == 0 && b);
  CHECK(AHardwareBuffer_allocate(&d, &other) == 0 && other && other != b);
  AHardwareBuffer_describe(b, &out);
  CHECK(out.width == 5 && out.height == 3 && out.layers == 1 && out.format == RGBA && out.usage == d.usage && out.stride >= 5);
  uint64_t id = 0, other_id = 0;
  CHECK(AHardwareBuffer_getId(b, &id) == 0 && AHardwareBuffer_getId(other, &other_id) == 0 && id != other_id);
  uint32_t* pixels = 0;
  CHECK(AHardwareBuffer_lock(b, CPU_WRITE, -1, 0, (void**)&pixels) == 0 && pixels);
  for (uint32_t y = 0; y < 3; ++y) {
    for (uint32_t x = 0; x < 5; ++x) pixels[y * out.stride + x] = 0xFF000000u | y << 8 | x;
  }
  int32_t fence = 7;
  CHECK(AHardwareBuffer_unlock(b, &fence) == 0 && fence == -1);
  void* again = 0;
  int32_t per_pixel = 0, per_stride = 0;
  const Rect part = {1, 1, 4, 3};
  CHECK(AHardwareBuffer_lockAndGetInfo(b, CPU_READ, -1, &part, &again, &per_pixel, &per_stride) == 0);
  CHECK(per_pixel == 4 && per_stride == (int32_t)out.stride * 4 && ((uint32_t*)again)[2 * out.stride + 4] == 0xFF000204u);
  CHECK(AHardwareBuffer_unlock(b, 0) == 0);
  // A lock without a processor's usage, a rectangle beyond the buffer.
  CHECK(AHardwareBuffer_lock(b, 0, -1, 0, &again) == BAD_VALUE);
  CHECK(AHardwareBuffer_lock(b, SAMPLED, -1, 0, &again) == BAD_VALUE);
  // One reference more, then the last two.
  AHardwareBuffer_acquire(b);
  AHardwareBuffer_release(b);
  AHardwareBuffer_describe(b, &out);
  CHECK(out.width == 5);
  AHardwareBuffer_release(b);
  AHardwareBuffer_release(other);

  // Bytes: one row.
  d = desc(1000, 1, BLOB, CPU_READ | CPU_WRITE);
  CHECK(AHardwareBuffer_allocate(&d, &b) == 0);
  AHardwareBuffer_release(b);
  d.height = 2;
  CHECK(AHardwareBuffer_isSupported(&d) == 0 && AHardwareBuffer_allocate(&d, &b) != 0);
  d = desc(0, 4, RGBA, CPU_READ);
  CHECK(AHardwareBuffer_allocate(&d, &b) != 0);

  // Y, Cb and Cr.
  d = desc(16, 8, YUV, CPU_READ | CPU_WRITE);
  CHECK(AHardwareBuffer_allocate(&d, &b) == 0);
  Planes planes;
  CHECK(AHardwareBuffer_lockPlanes(b, CPU_WRITE, -1, 0, &planes) == 0 && planes.planeCount == 3);
  CHECK(planes.planes[0].pixelStride == 1 && planes.planes[0].rowStride >= 16 && planes.planes[1].data && planes.planes[2].data);
  CHECK(planes.planes[1].pixelStride == planes.planes[2].pixelStride && planes.planes[1].rowStride == planes.planes[2].rowStride);
  CHECK(AHardwareBuffer_unlock(b, 0) == 0);
  AHardwareBuffer_release(b);
  return 0;
}

// --- AImageReader ---------------------------------------------------------------------------------------------

typedef struct AImageReader AImageReader;
typedef struct AImage AImage;
typedef struct ANativeWindow ANativeWindow;
typedef struct { void* context; void (*available)(void*, AImageReader*); } ImageListener;
typedef struct { void* context; void (*removed)(void*, AImageReader*, AHardwareBuffer*); } RemovedListener;
typedef struct { int32_t width, height, stride, format; void* bits; uint32_t reserved[6]; } WindowBuffer;
#define R(name) AImageReader_##name
#define I(name) AImage_##name
extern int R(new)(int32_t, int32_t, int32_t, int32_t, AImageReader**), R(newWithUsage)(int32_t, int32_t, int32_t, uint64_t, int32_t, AImageReader**),
    R(getWindow)(AImageReader*, ANativeWindow**), R(getWidth)(const AImageReader*, int32_t*), R(getHeight)(const AImageReader*, int32_t*),
    R(getFormat)(const AImageReader*, int32_t*), R(getMaxImages)(const AImageReader*, int32_t*), R(acquireNextImage)(AImageReader*, AImage**),
    R(acquireLatestImage)(AImageReader*, AImage**), R(setImageListener)(AImageReader*, ImageListener*),
    R(setBufferRemovedListener)(AImageReader*, RemovedListener*);
extern void R(delete)(AImageReader*), I(delete)(AImage*);
extern int I(getWidth)(const AImage*, int32_t*), I(getHeight)(const AImage*, int32_t*), I(getFormat)(const AImage*, int32_t*),
    I(getCropRect)(const AImage*, Rect*), I(getTimestamp)(const AImage*, int64_t*), I(getNumberOfPlanes)(const AImage*, int32_t*),
    I(getPlanePixelStride)(const AImage*, int, int32_t*), I(getPlaneRowStride)(const AImage*, int, int32_t*),
    I(getPlaneData)(const AImage*, int, uint8_t**, int*), I(getHardwareBuffer)(const AImage*, AHardwareBuffer**),
    I(getDataSpace)(const AImage*, int32_t*);
extern int32_t ANativeWindow_lock(ANativeWindow*, WindowBuffer*, Rect*), ANativeWindow_unlockAndPost(ANativeWindow*),
    ANativeWindow_getWidth(ANativeWindow*), ANativeWindow_getHeight(ANativeWindow*), ANativeWindow_getFormat(ANativeWindow*);
#define INVALID_OBJECT (-10003)
#define INVALID_PARAMETER (-10004)
#define NO_BUFFER (-30001)
#define MAX_ACQUIRED (-30002)
#define CANNOT_LOCK (-30003)

// An image of one colour in the window.
static int post(ANativeWindow* window, uint32_t color) {
  WindowBuffer b;
  CHECK(ANativeWindow_lock(window, &b, 0) == 0);
  for (int32_t y = 0; y < b.height; ++y) {
    for (int32_t x = 0; x < b.width; ++x) ((uint32_t*)b.bits)[y * b.stride + x] = color + (uint32_t)x;
  }
  CHECK(ANativeWindow_unlockAndPost(window) == 0);
  return 0;
}
#define POST(window, color) do { int line = post(window, color); if (line) return line; } while (0)

struct Seen { int images; long thread; AImageReader* reader; };
static void available(void* context, AImageReader* reader) {
  struct Seen* s = context;
  s->thread = pthread_self();
  s->reader = reader;
  __atomic_add_fetch(&s->images, 1, __ATOMIC_SEQ_CST);
}

int reader(void) {
  AImageReader* r = 0;
  ANativeWindow* window = 0;
  AImage *a = 0, *b = 0, *c = 0;
  int32_t v = 0;
  CHECK(R(new)(16, 8, RGBA, 2, &r) == 0 && r);
  CHECK(R(getWidth)(r, &v) == 0 && v == 16);
  CHECK(R(getHeight)(r, &v) == 0 && v == 8);
  CHECK(R(getFormat)(r, &v) == 0 && v == RGBA);
  CHECK(R(getMaxImages)(r, &v) == 0 && v == 2);
  CHECK(R(getWindow)(r, &window) == 0 && window);
  CHECK(ANativeWindow_getWidth(window) == 16 && ANativeWindow_getHeight(window) == 8 && ANativeWindow_getFormat(window) == RGBA);
  CHECK(R(acquireNextImage)(r, &a) == NO_BUFFER && !a);
  static struct Seen seen;
  ImageListener listener = {&seen, available};
  CHECK(R(setImageListener)(r, &listener) == 0);
  POST(window, 0xFF102000u);
  WAIT(GET(seen.images) == 1);
  CHECK(seen.reader == r && seen.thread != pthread_self());
  CHECK(R(acquireNextImage)(r, &a) == 0 && a);
  CHECK(I(getWidth)(a, &v) == 0 && v == 16);
  CHECK(I(getHeight)(a, &v) == 0 && v == 8);
  CHECK(I(getFormat)(a, &v) == 0 && v == RGBA);
  CHECK(I(getNumberOfPlanes)(a, &v) == 0 && v == 1);
  Rect crop;
  CHECK(I(getCropRect)(a, &crop) == 0 && crop.left == 0 && crop.top == 0 && crop.right == 16 && crop.bottom == 8);
  int64_t first = 0, second = 0;
  CHECK(I(getTimestamp)(a, &first) == 0 && first > 0);
  int32_t row = 0, pixel = 0;
  int length = 0;
  uint8_t* data = 0;
  CHECK(I(getPlanePixelStride)(a, 0, &pixel) == 0 && pixel == 4);
  CHECK(I(getPlaneRowStride)(a, 0, &row) == 0 && row >= 64);
  CHECK(I(getPlaneData)(a, 0, &data, &length) == 0 && length == row * 8);
  CHECK(*(uint32_t*)(data + 7 * row + 15 * 4) == 0xFF10200Fu);
  CHECK(I(getPlaneData)(a, 1, &data, &length) == INVALID_PARAMETER);
  // The same pixels by its buffer.
  AHardwareBuffer* buffer = 0;
  uint32_t* pixels = 0;
  Desc d;
  CHECK(I(getHardwareBuffer)(a, &buffer) == 0 && buffer);
  AHardwareBuffer_describe(buffer, &d);
  CHECK(d.width == 16 && d.height == 8 && d.format == RGBA);
  CHECK(AHardwareBuffer_lock(buffer, CPU_READ, -1, 0, (void**)&pixels) == 0 && pixels[3 * d.stride + 5] == 0xFF102005u);
  CHECK(AHardwareBuffer_unlock(buffer, 0) == 0);

  // Two at once, no third; a deleted image makes room and its buffer comes back.
  POST(window, 0xFF000100u);
  CHECK(R(acquireNextImage)(r, &b) == 0 && b);
  CHECK(I(getTimestamp)(b, &second) == 0 && second > first);
  POST(window, 0xFF000200u);
  CHECK(R(acquireNextImage)(r, &c) == MAX_ACQUIRED && !c);
  I(delete)(a);
  CHECK(R(acquireNextImage)(r, &c) == 0 && c);
  AHardwareBuffer* back = 0;
  CHECK(I(getHardwareBuffer)(c, &back) == 0 && back == buffer);
  CHECK(I(getPlaneData)(c, 0, &data, &length) == 0 && *(uint32_t*)data == 0xFF000200u);
  I(delete)(b);
  I(delete)(c);

  // The latest of those queued.
  POST(window, 0xFF000300u);
  POST(window, 0xFF000400u);
  CHECK(R(acquireLatestImage)(r, &a) == 0 && a);
  CHECK(I(getPlaneData)(a, 0, &data, &length) == 0 && *(uint32_t*)data == 0xFF000400u);
  CHECK(R(acquireLatestImage)(r, &b) == NO_BUFFER && !b);
  CHECK(R(setImageListener)(r, 0) == 0);
  // An image outlives its reader, closed.
  R(delete)(r);
  CHECK(I(getWidth)(a, &v) == INVALID_OBJECT);
  I(delete)(a);
  return 0;
}

// Black, white, red and blue as full range BT.601 (JFIF), in the planes of a YUV reader.
int yuv_reader(void) {
  static const struct { uint32_t rgba; int y, cb, cr; } colors[] = {
      {0xFF000000u, 0, 128, 128}, {0xFFFFFFFFu, 255, 128, 128}, {0xFF0000F0u, 72, 87, 249}, {0xFFF00000u, 27, 248, 108}};
  AImageReader* r = 0;
  ANativeWindow* window = 0;
  CHECK(R(newWithUsage)(16, 8, YUV, CPU_READ, 3, &r) == 0);
  CHECK(R(getWindow)(r, &window) == 0);
  for (int i = 0; i < 4; ++i) {
    WindowBuffer b;
    CHECK(ANativeWindow_lock(window, &b, 0) == 0);
    for (int32_t p = 0; p < b.stride * b.height; ++p) ((uint32_t*)b.bits)[p] = colors[i].rgba;
    CHECK(ANativeWindow_unlockAndPost(window) == 0);
    AImage* a = 0;
    int32_t v = 0, space = 0;
    CHECK(R(acquireNextImage)(r, &a) == 0);
    CHECK(I(getNumberOfPlanes)(a, &v) == 0 && v == 3 && I(getFormat)(a, &v) == 0 && v == YUV);
    CHECK(I(getDataSpace)(a, &space) == 0 && space == 0x08C20000);
    const int wanted[] = {colors[i].y, colors[i].cb, colors[i].cr};
    for (int plane = 0; plane < 3; ++plane) {
      uint8_t* data = 0;
      int length = 0;
      int32_t row = 0, pixel = 0;
      CHECK(I(getPlaneRowStride)(a, plane, &row) == 0 && I(getPlanePixelStride)(a, plane, &pixel) == 0);
      CHECK(I(getPlaneData)(a, plane, &data, &length) == 0);
      const int last = plane ? row * 3 + pixel * 7 : row * 7 + 15;
      CHECK(length == last + 1);
      const int off = data[last] - wanted[plane];
      if (off < -3 || off > 3) return 1000 + i * 100 + plane * 10;
    }
    I(delete)(a);
  }
  R(delete)(r);

  // PRIVATE: no plane for the processor, the pixels by the buffer only.
  AImage* a = 0;
  int32_t v = 0;
  uint8_t* data = 0;
  CHECK(R(newWithUsage)(16, 8, PRIVATE, SAMPLED, 3, &r) == 0 && R(getWindow)(r, &window) == 0);
  POST(window, 0xFF000500u);
  CHECK(R(acquireNextImage)(r, &a) == 0 && I(getNumberOfPlanes)(a, &v) == 0 && v == 0);
  CHECK(I(getPlaneData)(a, 0, &data, &v) == CANNOT_LOCK);
  AHardwareBuffer* buffer = 0;
  CHECK(I(getHardwareBuffer)(a, &buffer) == 0 && buffer);
  I(delete)(a);
  R(delete)(r);
  CHECK(R(new)(0, 8, RGBA, 2, &r) != 0);
  return 0;
}

// --- EGLImage, textures --------------------------------------------------------------------------------------------

typedef void *EGLDisplay, *EGLConfig, *EGLSurface, *EGLContext, *EGLImage;
extern EGLDisplay eglGetDisplay(void*);
extern unsigned eglInitialize(EGLDisplay, int32_t*, int32_t*), eglChooseConfig(EGLDisplay, const int32_t*, EGLConfig*, int32_t, int32_t*),
    eglMakeCurrent(EGLDisplay, EGLSurface, EGLSurface, EGLContext), eglDestroyContext(EGLDisplay, EGLContext),
    eglDestroySurface(EGLDisplay, EGLSurface);
extern EGLContext eglCreateContext(EGLDisplay, EGLConfig, EGLContext, const int32_t*);
extern EGLSurface eglCreatePbufferSurface(EGLDisplay, EGLConfig, const int32_t*);
extern int32_t eglGetError(void);
extern void* eglGetProcAddress(const char*);
extern void* eglGetNativeClientBufferANDROID(const AHardwareBuffer*);
typedef EGLImage CreateImage(EGLDisplay, EGLContext, unsigned, void*, const int32_t*);
typedef unsigned DestroyImage(EGLDisplay, EGLImage);

extern void glEGLImageTargetTexture2DOES(unsigned, void*), glGenTextures(int, unsigned*), glDeleteTextures(int, const unsigned*),
    glBindTexture(unsigned, unsigned), glTexParameteri(unsigned, unsigned, int), glGenFramebuffers(int, unsigned*),
    glDeleteFramebuffers(int, const unsigned*), glBindFramebuffer(unsigned, unsigned),
    glFramebufferTexture2D(unsigned, unsigned, unsigned, unsigned, int), glViewport(int, int, int, int), glClearColor(float, float, float, float),
    glClear(unsigned), glFinish(void), glFlush(void), glReadPixels(int, int, int, int, unsigned, unsigned, void*), glPixelStorei(unsigned, int),
    glTexSubImage2D(unsigned, int, int, int, int, int, unsigned, unsigned, const void*), glShaderSource(unsigned, int, const char* const*, const int*),
    glCompileShader(unsigned), glAttachShader(unsigned, unsigned), glLinkProgram(unsigned), glUseProgram(unsigned),
    glDrawArrays(unsigned, int, int), glVertexAttribPointer(unsigned, int, unsigned, uint8_t, int, const void*), glEnableVertexAttribArray(unsigned),
    glGetVertexAttribPointerv(unsigned, unsigned, void**), glGetProgramiv(unsigned, unsigned, int*), glGetIntegerv(unsigned, int*),
    glEnable(unsigned), glDisable(unsigned), glScissor(int, int, int, int);
extern unsigned glCreateShader(unsigned), glCreateProgram(void), glGetError(void), glCheckFramebufferStatus(unsigned);
extern int glGetAttribLocation(unsigned, const char*);
enum { TEXTURE_2D = 0x0DE1, EXTERNAL = 0x8D65, FRAMEBUFFER = 0x8D40, COLOR0 = 0x8CE0, COLOR_BIT = 0x4000, GL_RGBA = 0x1908, UBYTE = 0x1401,
       TRIANGLE_STRIP = 5, GL_FLOAT = 0x1406, SCISSOR = 0x0C11 };

static int near(uint32_t a, uint32_t b, int tolerance) {
  for (int shift = 0; shift < 32; shift += 8) {
    const int off = (int)(a >> shift & 0xFF) - (int)(b >> shift & 0xFF);
    if (off < -tolerance || off > tolerance) return 0;
  }
  return 1;
}
static uint32_t pixel_of(AHardwareBuffer* b, uint32_t x, uint32_t y) {
  Desc d;
  uint32_t *pixels = 0, value = 0;
  AHardwareBuffer_describe(b, &d);
  if (AHardwareBuffer_lock(b, CPU_READ, -1, 0, (void**)&pixels) == 0) value = pixels[y * d.stride + x];
  AHardwareBuffer_unlock(b, 0);
  return value;
}
static unsigned program(const char* fragment) {
  static const char* vertex = "attribute vec2 p; varying vec2 t; void main() { t = p * 0.5 + 0.5; gl_Position = vec4(p, 0.0, 1.0); }";
  const unsigned v = glCreateShader(0x8B31), f = glCreateShader(0x8B30), id = glCreateProgram();
  glShaderSource(v, 1, &vertex, 0);
  glShaderSource(f, 1, &fragment, 0);
  glCompileShader(v);
  glCompileShader(f);
  glAttachShader(id, v);
  glAttachShader(id, f);
  glLinkProgram(id);
  int ok = 0;
  glGetProgramiv(id, 0x8B82, &ok);
  return ok ? id : 0;
}
static uint32_t read_pixel(int x, int y) {
  uint32_t value = 0;
  glReadPixels(x, y, 1, 1, GL_RGBA, UBYTE, &value);
  return value;
}

int drawn(void) {
  const EGLDisplay display = eglGetDisplay(0);
  if (!display || !eglInitialize(display, 0, 0)) return -1;
  const int32_t wanted[] = {0x3033, 1, 0x3040, 4, 0x3024, 8, 0x3038}, version[] = {0x3098, 3, 0x3038}, size[] = {0x3057, 8, 0x3056, 8, 0x3038};
  EGLConfig config = 0;
  int32_t n = 0;
  if (!eglChooseConfig(display, wanted, &config, 1, &n) || n != 1) return -1;
  const EGLContext context = eglCreateContext(display, config, 0, version), second = context ? eglCreateContext(display, config, context, version) : 0;
  const EGLSurface surface = eglCreatePbufferSurface(display, config, size), surface2 = eglCreatePbufferSurface(display, config, size);
  if (!context || !surface || !eglMakeCurrent(display, surface, surface, context)) return -1;
  CreateImage* create = (CreateImage*)eglGetProcAddress("eglCreateImageKHR");
  DestroyImage* destroy = (DestroyImage*)eglGetProcAddress("eglDestroyImageKHR");
  CHECK(create && destroy && second && surface2);
  CHECK(eglGetProcAddress("glEGLImageTargetTexture2DOES") == (void*)&glEGLImageTargetTexture2DOES);

  Desc d = desc(8, 4, RGBA, CPU_READ | CPU_WRITE | SAMPLED | COLOR_OUTPUT);
  AHardwareBuffer* b = 0;
  CHECK(AHardwareBuffer_allocate(&d, &b) == 0);
  AHardwareBuffer_describe(b, &d);
  uint32_t* pixels = 0;
  CHECK(AHardwareBuffer_lock(b, CPU_WRITE, -1, 0, (void**)&pixels) == 0);
  for (uint32_t i = 0; i < d.stride * 4; ++i) pixels[i] = 0xFF203040u;
  CHECK(AHardwareBuffer_unlock(b, 0) == 0);

  const int32_t preserved[] = {0x30D2, 1, 0x3038};
  void* client = eglGetNativeClientBufferANDROID(b);
  CHECK(client);
  CHECK(create(display, 0, 0x30B1, client, 0) == 0 && eglGetError() == 0x300C);         // another target: EGL_BAD_PARAMETER
  CHECK(create(display, context, 0x3140, client, 0) == 0 && eglGetError() == 0x3006);  // with a context: EGL_BAD_CONTEXT
  const EGLImage image = create(display, 0, 0x3140, client, preserved);
  CHECK(image && eglGetError() == 0x3000);

  unsigned texture[4], framebuffer[2];
  glGenTextures(4, texture);
  glGenFramebuffers(2, framebuffer);
  glBindTexture(TEXTURE_2D, texture[0]);
  glEGLImageTargetTexture2DOES(TEXTURE_2D, 0);
  CHECK(glGetError() == 0x0501);
  glPixelStorei(0x0CF5, 8);  // the application's own unpacking, which is not the buffer's
  glEGLImageTargetTexture2DOES(TEXTURE_2D, image);
  int alignment = 0;
  glGetIntegerv(0x0CF5, &alignment);
  CHECK(glGetError() == 0 && alignment == 8);
  glPixelStorei(0x0CF5, 4);
  CHECK(destroy(display, image) == 1);  // the texture keeps the buffer
  CHECK(destroy(display, image) == 0 && eglGetError() == 0x300C);

  // Drawn by the graphics card, seen by the processor.
  glBindFramebuffer(FRAMEBUFFER, framebuffer[0]);
  glFramebufferTexture2D(FRAMEBUFFER, COLOR0, TEXTURE_2D, texture[0], 0);
  CHECK(glCheckFramebufferStatus(FRAMEBUFFER) == 0x8CD5);
  CHECK(read_pixel(3, 2) == 0xFF203040u);
  glEnable(SCISSOR);
  glScissor(0, 0, 4, 4);
  glClearColor(1, 0, 0, 1);
  glClear(COLOR_BIT);
  glDisable(SCISSOR);
  glFinish();
  CHECK(pixel_of(b, 1, 1) == 0xFF0000FFu && pixel_of(b, 5, 1) == 0xFF203040u);
  // Again, without a change of target.
  glClearColor(0, 1, 0, 1);
  glClear(COLOR_BIT);
  glFlush();
  CHECK(pixel_of(b, 5, 1) == 0xFF00FF00u);

  // Written by the processor, sampled by the graphics card.
  CHECK(AHardwareBuffer_lock(b, CPU_WRITE, -1, 0, (void**)&pixels) == 0);
  for (uint32_t i = 0; i < d.stride * 4; ++i) pixels[i] = 0xFF908070u;
  CHECK(AHardwareBuffer_unlock(b, 0) == 0);
  glBindFramebuffer(FRAMEBUFFER, 0);
  glViewport(0, 0, 8, 8);
  glTexParameteri(TEXTURE_2D, 0x2801, 0x2600);
  glTexParameteri(TEXTURE_2D, 0x2800, 0x2600);
  const unsigned flat = program("precision mediump float; varying vec2 t; uniform sampler2D s; void main() { gl_FragColor = texture2D(s, t); }");
  CHECK(flat);
  glUseProgram(flat);
  static const float corners[] = {-1, -1, 1, -1, -1, 1, 1, 1};
  const int at = glGetAttribLocation(flat, "p");
  glVertexAttribPointer((unsigned)at, 2, GL_FLOAT, 0, 0, corners);
  glEnableVertexAttribArray((unsigned)at);
  void* pointer = 0;
  glGetVertexAttribPointerv((unsigned)at, 0x8645, &pointer);
  CHECK(pointer == (void*)corners);
  glDrawArrays(TRIANGLE_STRIP, 0, 4);
  CHECK(read_pixel(4, 4) == 0xFF908070u);

  // A part of the texture given by the application.
  static const uint32_t square[4] = {0xFF111111u, 0xFF222222u, 0xFF333333u, 0xFF444444u};
  glTexSubImage2D(TEXTURE_2D, 0, 2, 1, 2, 2, GL_RGBA, UBYTE, square);
  glFinish();
  CHECK(pixel_of(b, 2, 1) == 0xFF111111u && pixel_of(b, 3, 2) == 0xFF444444u && pixel_of(b, 0, 0) == 0xFF908070u);

  // Two textures of a buffer in two contexts of a share group: what one draws, the other samples once the first has flushed.
  const EGLImage shared = create(display, 0, 0x3140, client, 0);
  glBindTexture(TEXTURE_2D, texture[1]);
  glEGLImageTargetTexture2DOES(TEXTURE_2D, shared);
  glTexParameteri(TEXTURE_2D, 0x2801, 0x2600);
  glTexParameteri(TEXTURE_2D, 0x2800, 0x2600);
  CHECK(eglMakeCurrent(display, surface2, surface2, second) == 1);
  glBindFramebuffer(FRAMEBUFFER, framebuffer[1]);
  unsigned own = 0;
  glGenFramebuffers(1, &own);
  glBindFramebuffer(FRAMEBUFFER, own);
  glFramebufferTexture2D(FRAMEBUFFER, COLOR0, TEXTURE_2D, texture[0], 0);
  glClearColor(0, 0, 1, 1);
  glClear(COLOR_BIT);
  CHECK(eglMakeCurrent(display, surface, surface, context) == 1);
  glBindFramebuffer(FRAMEBUFFER, 0);
  glBindTexture(TEXTURE_2D, texture[1]);
  glDrawArrays(TRIANGLE_STRIP, 0, 4);
  CHECK(read_pixel(4, 4) == 0xFFFF0000u && pixel_of(b, 7, 3) == 0xFFFF0000u);
  CHECK(destroy(display, shared) == 1);

  // A video's image (YUV) as an external texture, and only so.
  Desc yuv = desc(8, 8, YUV, CPU_READ | CPU_WRITE | SAMPLED);
  AHardwareBuffer* picture = 0;
  Planes planes;
  CHECK(AHardwareBuffer_allocate(&yuv, &picture) == 0 && AHardwareBuffer_lockPlanes(picture, CPU_WRITE, -1, 0, &planes) == 0);
  static const uint8_t red[3] = {81, 90, 240};  // red, in video range
  for (int plane = 0; plane < 3; ++plane) {
    const uint32_t side = plane ? 4 : 8;
    for (uint32_t y = 0; y < side; ++y) {
      for (uint32_t x = 0; x < side; ++x) {
        ((uint8_t*)planes.planes[plane].data)[y * planes.planes[plane].rowStride + x * planes.planes[plane].pixelStride] = red[plane];
      }
    }
  }
  CHECK(AHardwareBuffer_unlock(picture, 0) == 0);
  const EGLImage video = create(display, 0, 0x3140, eglGetNativeClientBufferANDROID(picture), 0);
  CHECK(video);
  glBindTexture(TEXTURE_2D, texture[2]);
  glEGLImageTargetTexture2DOES(TEXTURE_2D, video);
  CHECK(glGetError() == 0x0502);
  glBindTexture(EXTERNAL, texture[3]);
  glEGLImageTargetTexture2DOES(EXTERNAL, video);
  CHECK(glGetError() == 0);
  const unsigned external = program("#extension GL_OES_EGL_image_external : require\nprecision mediump float; varying vec2 t; "
                                    "uniform samplerExternalOES s; void main() { gl_FragColor = texture2D(s, t); }");
  CHECK(external);
  glUseProgram(external);
  glDrawArrays(TRIANGLE_STRIP, 0, 4);
  CHECK(near(read_pixel(4, 4), 0xFF0000FFu, 3));
  CHECK(destroy(display, video) == 1);

  glDeleteTextures(4, texture);
  glDeleteFramebuffers(2, framebuffer);
  CHECK(glGetError() == 0);
  AHardwareBuffer_release(picture);
  AHardwareBuffer_release(b);
  CHECK(eglGetNativeClientBufferANDROID(0) == 0 && eglGetError() == 0x300C);
  CHECK(eglMakeCurrent(display, 0, 0, 0) == 1);
  eglDestroyContext(display, second);
  eglDestroyContext(display, context);
  eglDestroySurface(display, surface);
  eglDestroySurface(display, surface2);
  return 0;
}
