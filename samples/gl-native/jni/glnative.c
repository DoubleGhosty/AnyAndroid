// libglnative.so of the gl-native sample (ADR-014, GL3), for x86_64 and arm64-v8a, built by clang
// and lld without the NDK (the declarations are those of its headers). Each SurfaceView gives its
// Surface to a thread made by pthread_create, as a game engine does:
//  - the upper one draws with OpenGL ES 3 through its own EGL display, context and window surface.
//    The scene goes through what differs from desktop OpenGL (a shader without #version, points of
//    gl_PointSize with gl_PointCoord, GL_BACK, framebuffer 0) and through functions of nine and ten
//    arguments, floats after an integer, matrices, client vertices;
//  - the lower one writes the pixels itself: ANativeWindow_setBuffersGeometry to 4x2 RGB565 pixels,
//    ANativeWindow_lock and unlockAndPost; the compositor enlarges them.
// The threads log what they see, then keep their surface until surfaceDestroyed.
// The upper one also reads a SurfaceTexture made by the application, through its ASurfaceTexture: an image written in its
// window by the processor, sampled as an external texture.
#include <stddef.h>
#include <stdint.h>

typedef void* jobject;
typedef const void* const* JNIEnv;
typedef uint8_t jboolean;

typedef struct ANativeWindow ANativeWindow;
typedef struct { int32_t width, height, stride, format; void* bits; uint32_t reserved[6]; } ANativeWindow_Buffer;
typedef struct { int32_t left, top, right, bottom; } ARect;
extern ANativeWindow* ANativeWindow_fromSurface(JNIEnv*, jobject);
extern void ANativeWindow_acquire(ANativeWindow*);
extern void ANativeWindow_release(ANativeWindow*);
extern int32_t ANativeWindow_getWidth(ANativeWindow*);
extern int32_t ANativeWindow_getHeight(ANativeWindow*);
extern int32_t ANativeWindow_getFormat(ANativeWindow*);
extern int32_t ANativeWindow_setBuffersGeometry(ANativeWindow*, int32_t, int32_t, int32_t);
extern int32_t ANativeWindow_lock(ANativeWindow*, ANativeWindow_Buffer*, ARect*);
extern int32_t ANativeWindow_unlockAndPost(ANativeWindow*);

typedef struct ASurfaceTexture ASurfaceTexture;
extern ASurfaceTexture* ASurfaceTexture_fromSurfaceTexture(JNIEnv*, jobject);
extern void ASurfaceTexture_release(ASurfaceTexture*);
extern ANativeWindow* ASurfaceTexture_acquireANativeWindow(ASurfaceTexture*);
extern int ASurfaceTexture_attachToGLContext(ASurfaceTexture*, uint32_t);
extern int ASurfaceTexture_detachFromGLContext(ASurfaceTexture*);
extern int ASurfaceTexture_updateTexImage(ASurfaceTexture*);
extern void ASurfaceTexture_getTransformMatrix(ASurfaceTexture*, float[16]);
extern int64_t ASurfaceTexture_getTimestamp(ASurfaceTexture*);

typedef void *EGLDisplay, *EGLConfig, *EGLSurface, *EGLContext;
extern EGLDisplay eglGetDisplay(void*);
extern unsigned eglInitialize(EGLDisplay, int32_t*, int32_t*);
extern unsigned eglChooseConfig(EGLDisplay, const int32_t*, EGLConfig*, int32_t, int32_t*);
extern unsigned eglGetConfigAttrib(EGLDisplay, EGLConfig, int32_t, int32_t*);
extern EGLSurface eglCreateWindowSurface(EGLDisplay, EGLConfig, ANativeWindow*, const int32_t*);
extern EGLContext eglCreateContext(EGLDisplay, EGLConfig, EGLContext, const int32_t*);
extern unsigned eglMakeCurrent(EGLDisplay, EGLSurface, EGLSurface, EGLContext);
extern unsigned eglQuerySurface(EGLDisplay, EGLSurface, int32_t, int32_t*);
extern unsigned eglSwapBuffers(EGLDisplay, EGLSurface);
extern unsigned eglSwapInterval(EGLDisplay, int32_t);
extern unsigned eglDestroySurface(EGLDisplay, EGLSurface);
extern unsigned eglDestroyContext(EGLDisplay, EGLContext);
extern EGLContext eglGetCurrentContext(void);
extern int32_t eglGetError(void);
extern const char* eglQueryString(EGLDisplay, int32_t);
extern void* eglGetProcAddress(const char*);

extern void glViewport(int, int, int, int);
extern void glClearColor(float, float, float, float);
extern void glClear(unsigned);
extern unsigned glGetError(void);
extern const char* glGetString(unsigned);
extern const char* glGetStringi(unsigned, unsigned);
extern void glGetIntegerv(unsigned, int*);
extern unsigned glCreateShader(unsigned);
extern void glShaderSource(unsigned, int, const char* const*, const int*);
extern void glCompileShader(unsigned);
extern unsigned glCreateProgram(void);
extern void glAttachShader(unsigned, unsigned);
extern void glBindAttribLocation(unsigned, unsigned, const char*);
extern void glLinkProgram(unsigned);
extern void glGetProgramiv(unsigned, unsigned, int*);
extern void glGetProgramInfoLog(unsigned, int, int*, char*);
extern void glUseProgram(unsigned);
extern int glGetUniformLocation(unsigned, const char*);
extern void glUniform4f(int, float, float, float, float);
extern void glUniform1f(int, float);
extern void glUniformMatrix4fv(int, int, uint8_t, const float*);
extern void glVertexAttribPointer(unsigned, int, unsigned, uint8_t, int, const void*);
extern void glEnableVertexAttribArray(unsigned);
extern void glDrawArrays(unsigned, int, int);
extern void glGenTextures(int, unsigned*);
extern void glBindTexture(unsigned, unsigned);
extern void glTexImage2D(unsigned, int, int, int, int, int, unsigned, unsigned, const void*);
extern void glGenFramebuffers(int, unsigned*);
extern void glBindFramebuffer(unsigned, unsigned);
extern void glDeleteFramebuffers(int, const unsigned*);
extern void glFramebufferTexture2D(unsigned, unsigned, unsigned, unsigned, int);
extern unsigned glCheckFramebufferStatus(unsigned);
extern void glBlitFramebuffer(int, int, int, int, int, int, int, int, unsigned, unsigned);
extern void glDrawBuffers(int, const unsigned*);
extern void glReadBuffer(unsigned);
extern void glInvalidateFramebuffer(unsigned, int, const unsigned*);
extern void glGetFramebufferAttachmentParameteriv(unsigned, unsigned, unsigned, int*);
extern void glReadPixels(int, int, int, int, unsigned, unsigned, void*);

extern int __android_log_print(int, const char*, const char*, ...);
extern void* dlopen(const char*, int);
extern void* dlsym(void*, const char*);
struct timespec { long tv_sec; long tv_nsec; };
extern int clock_gettime(int, struct timespec*);
typedef struct { int32_t state[10]; } pthread_mutex_t;
typedef struct { int32_t state[12]; } pthread_cond_t;
extern int pthread_create(long*, const void*, void* (*)(void*), void*);
extern int pthread_join(long, void**);
extern int pthread_mutex_lock(pthread_mutex_t*);
extern int pthread_mutex_unlock(pthread_mutex_t*);
extern int pthread_cond_wait(pthread_cond_t*, pthread_mutex_t*);
extern int pthread_cond_broadcast(pthread_cond_t*);

#define LOG(...) __android_log_print(4 /* INFO */, "gl-native", __VA_ARGS__)
#ifdef __aarch64__
#define ABI "arm64-v8a"
#else
#define ABI "x86_64"
#endif

// vsnprintf as dlsym gives it: its va_list is the caller's ABI's.
typedef int (*Format)(char*, unsigned long, const char*, __builtin_va_list);
static void format_with(Format f, char* out, unsigned long size, const char* format, ...) {
  __builtin_va_list args;
  __builtin_va_start(args, format);
  f(out, size, format, args);
  __builtin_va_end(args);
}

enum {
  EGL_NONE = 0x3038, EGL_RED_SIZE = 0x3024, EGL_ALPHA_SIZE = 0x3021, EGL_DEPTH_SIZE = 0x3025,
  EGL_RENDERABLE_TYPE = 0x3040, EGL_OPENGL_ES3_BIT = 0x40, EGL_NATIVE_VISUAL_ID = 0x302E,
  EGL_CONTEXT_CLIENT_VERSION = 0x3098, EGL_WIDTH = 0x3057, EGL_HEIGHT = 0x3056, EGL_VERSION = 0x3054,
  GL_COLOR_BUFFER_BIT = 0x4000, GL_DEPTH_BUFFER_BIT = 0x100, GL_VERSION = 0x1F02, GL_EXTENSIONS = 0x1F03,
  GL_NUM_EXTENSIONS = 0x821D, GL_VIEWPORT = 0x0BA2, GL_VERTEX_SHADER = 0x8B31, GL_FRAGMENT_SHADER = 0x8B30,
  GL_LINK_STATUS = 0x8B82, GL_FLOAT = 0x1406, GL_TRIANGLES = 4, GL_TRIANGLE_STRIP = 5, GL_POINTS = 0, GL_TEXTURE_2D = 0x0DE1,
  GL_RGBA = 0x1908, GL_UNSIGNED_BYTE = 0x1401, GL_FRAMEBUFFER = 0x8D40, GL_READ_FRAMEBUFFER = 0x8CA8,
  GL_DRAW_FRAMEBUFFER = 0x8CA9, GL_COLOR_ATTACHMENT0 = 0x8CE0, GL_FRAMEBUFFER_COMPLETE = 0x8CD5, GL_NEAREST = 0x2600,
  GL_BACK = 0x0405, GL_DEPTH = 0x1801, GL_FRAMEBUFFER_BINDING = 0x8CA6, GL_OBJECT_TYPE = 0x8CD0, GL_FRAMEBUFFER_DEFAULT = 0x8218,
};

typedef struct {
  ANativeWindow* window;
  long thread;
  int gl, running;
} Renderer;
static Renderer g_renderers[2];
static ASurfaceTexture* g_texture;
static pthread_mutex_t g_lock;
static pthread_cond_t g_changed;
static int g_pixels_sent;  // the lower window is drawn: the upper one follows, for an ordered log

static void wait_for_stop(Renderer* r) {
  pthread_mutex_lock(&g_lock);
  while (r->running) pthread_cond_wait(&g_changed, &g_lock);
  pthread_mutex_unlock(&g_lock);
}

static long millis(void) {
  struct timespec t;
  clock_gettime(1 /* CLOCK_MONOTONIC */, &t);
  return t.tv_sec * 1000 + t.tv_nsec / 1000000;
}

// Shaders of OpenGL ES 2: no #version, precision required, gl_PointCoord always there.
static const char* const kVertex[] = {
    "attribute vec2 position;\n", "uniform mat4 transform;\nuniform float size;\n",
    "void main() { gl_Position = transform * vec4(position, 0.0, 1.0); gl_PointSize = size; }\n"};
static const char kFragment[] =
    "precision mediump float;\nuniform vec4 color;\nuniform float round_point;\n"
    "void main() {\n"
    "  if (round_point > 0.5 && distance(gl_PointCoord, vec2(0.5)) > 0.5) discard;\n"
    "  gl_FragColor = color;\n"
    "}\n";

static const char* const kExternal =
    "#extension GL_OES_EGL_image_external : require\n"
    "precision mediump float;\n"
    "uniform samplerExternalOES image;\n"
    "void main() { gl_FragColor = texture2D(image, vec2(0.5)); }\n";

static unsigned program(const char* fragment) {
  unsigned p = glCreateProgram();
  unsigned v = glCreateShader(GL_VERTEX_SHADER), f = glCreateShader(GL_FRAGMENT_SHADER);
  glShaderSource(v, 3, kVertex, 0);
  glShaderSource(f, 1, &fragment, 0);
  glCompileShader(v);
  glCompileShader(f);
  glAttachShader(p, v);
  glAttachShader(p, f);
  glBindAttribLocation(p, 0, "position");
  glLinkProgram(p);
  int linked = 0;
  glGetProgramiv(p, GL_LINK_STATUS, &linked);
  if (!linked) {
    char text[512] = "";
    glGetProgramInfoLog(p, sizeof text, 0, text);
    LOG("programme refusé : %s", text);
  }
  return p;
}

// new SurfaceTexture(false), without a texture until a context takes it.
static ASurfaceTexture* surface_texture(JNIEnv* env) {
  jobject (*find_class)(JNIEnv*, const char*) = (jobject (*)(JNIEnv*, const char*))(*env)[6];
  void* (*method)(JNIEnv*, jobject, const char*, const char*) = (void* (*)(JNIEnv*, jobject, const char*, const char*))(*env)[33];
  jobject (*new_object)(JNIEnv*, jobject, void*, ...) = (jobject (*)(JNIEnv*, jobject, void*, ...))(*env)[28];
  jobject cls = find_class(env, "android/graphics/SurfaceTexture");
  return ASurfaceTexture_fromSurfaceTexture(env, new_object(env, cls, method(env, cls, "<init>", "(Z)V"), 0));
}

static void read_surface_texture(void) {
  unsigned texture = 0;
  glGenTextures(1, &texture);
  const int attached = ASurfaceTexture_attachToGLContext(g_texture, texture), again = ASurfaceTexture_attachToGLContext(g_texture, texture);
  ANativeWindow* window = ASurfaceTexture_acquireANativeWindow(g_texture);
  ANativeWindow_setBuffersGeometry(window, 4, 4, 1 /* WINDOW_FORMAT_RGBA_8888 */);
  ANativeWindow_Buffer b = {0};
  if (ANativeWindow_lock(window, &b, 0) == 0) {
    for (int i = 0; i < b.stride * b.height; ++i) ((uint32_t*)b.bits)[i] = 0xFF996633;
  }
  const int posted = ANativeWindow_unlockAndPost(window), updated = ASurfaceTexture_updateTexImage(g_texture);
  float m[16] = {0};
  ASurfaceTexture_getTransformMatrix(g_texture, m);
  static const float corners[] = {-1, -1, 1, -1, -1, 1, 1, 1}, identity[16] = {1, 0, 0, 0, 0, 1, 0, 0, 0, 0, 1, 0, 0, 0, 0, 1};
  unsigned p = program(kExternal);
  glUseProgram(p);
  glUniformMatrix4fv(glGetUniformLocation(p, "transform"), 1, 0, identity);
  glEnableVertexAttribArray(0);
  glVertexAttribPointer(0, 2, GL_FLOAT, 0, 0, corners);
  glDrawArrays(GL_TRIANGLE_STRIP, 0, 4);
  uint8_t pixel[4] = {0};
  glReadPixels(1, 1, 1, 1, GL_RGBA, GL_UNSIGNED_BYTE, pixel);
  LOG("ASurfaceTexture : attachée %d puis %d, image de %dx%d envoyée %d et prise %d, matrice %.0f %.0f %.0f, heure %d, pixel %02X%02X%02X%02X",
      attached, again, b.width, b.height, posted, updated, m[0], m[5], m[13], ASurfaceTexture_getTimestamp(g_texture) > 0, pixel[0],
      pixel[1], pixel[2], pixel[3]);
  const int detached = ASurfaceTexture_detachFromGLContext(g_texture), without = ASurfaceTexture_updateTexImage(g_texture);
  LOG("ASurfaceTexture : détachée %d, prise sans contexte %d, glGetError 0x%x", detached, without, glGetError());
  ANativeWindow_release(window);
  ASurfaceTexture_release(g_texture);
}

static void* draw_gl(void* arg) {
  Renderer* r = arg;
  pthread_mutex_lock(&g_lock);
  while (r->running && !g_pixels_sent) pthread_cond_wait(&g_changed, &g_lock);
  pthread_mutex_unlock(&g_lock);
  static const int32_t wanted[] = {EGL_RENDERABLE_TYPE, EGL_OPENGL_ES3_BIT, EGL_RED_SIZE, 8, EGL_ALPHA_SIZE, 8, EGL_DEPTH_SIZE, 16, EGL_NONE};
  static const int32_t es3[] = {EGL_CONTEXT_CLIENT_VERSION, 3, EGL_NONE};
  EGLDisplay display = eglGetDisplay(0);
  int32_t major = 0, minor = 0, count = 0, format = 0, width = 0, height = 0;
  EGLConfig config = 0;
  if (!eglInitialize(display, &major, &minor)) {
    LOG("[SKIP] aucun pilote OpenGL : eglInitialize 0x%x", eglGetError());
    wait_for_stop(r);
    return 0;
  }
  eglChooseConfig(display, wanted, &config, 1, &count);
  eglGetConfigAttrib(display, config, EGL_NATIVE_VISUAL_ID, &format);
  ANativeWindow_setBuffersGeometry(r->window, 0, 0, format);
  EGLSurface surface = eglCreateWindowSurface(display, config, r->window, 0);
  EGLContext context = eglCreateContext(display, config, 0, es3);
  unsigned current = eglMakeCurrent(display, surface, surface, context);
  eglQuerySurface(display, surface, EGL_WIDTH, &width);
  eglQuerySurface(display, surface, EGL_HEIGHT, &height);
  int viewport[4] = {0}, extensions = 0;
  glGetIntegerv(GL_VIEWPORT, viewport);
  glGetIntegerv(GL_NUM_EXTENSIONS, &extensions);
  LOG("%s : EGL %d.%d (%s), %s, contexte courant %d %d, 0x%x", ABI, major, minor, eglQueryString(display, EGL_VERSION),
      glGetString(GL_VERSION), current, eglGetCurrentContext() == context, eglGetError());
  LOG("fenêtre : même taille %d, viewport initial %d, format %d ; extensions énumérées %d",
      width == ANativeWindow_getWidth(r->window) && height == ANativeWindow_getHeight(r->window),
      viewport[0] == 0 && viewport[1] == 0 && viewport[2] == width && viewport[3] == height, format,
      extensions > 1 && glGetStringi(GL_EXTENSIONS, 0) != 0 && glGetStringi(GL_EXTENSIONS, extensions - 1) != 0);

  void* library = dlopen("libGLESv2.so", 2);
  void (*clear)(unsigned) = (void (*)(unsigned))dlsym(library, "glClear");
  void (*vertex_arrays)(int, unsigned*) = (void (*)(int, unsigned*))eglGetProcAddress("glGenVertexArraysOES");
  unsigned array = 0;
  if (vertex_arrays) vertex_arrays(1, &array);
  Format format_function = (Format)dlsym(0 /* RTLD_DEFAULT */, "vsnprintf");
  char text[32] = "";
  if (format_function) format_with(format_function, text, sizeof text, "%d %.2f %s", 7, 1.5, "ok");
  LOG("dlsym : vsnprintf « %s »", text);
  LOG("dlsym : glClear identique %d, eglGetProcAddress : glGenVertexArraysOES %d, nom inconnu %d", clear == &glClear,
      array != 0, eglGetProcAddress("glInconnue") == 0);

  // Framebuffer 0 under its OpenGL ES names.
  const unsigned back = GL_BACK, depth = GL_DEPTH;
  int binding = -1, type = 0;
  glDrawBuffers(1, &back);
  glReadBuffer(GL_BACK);
  glGetIntegerv(GL_FRAMEBUFFER_BINDING, &binding);
  glGetFramebufferAttachmentParameteriv(GL_FRAMEBUFFER, GL_BACK, GL_OBJECT_TYPE, &type);
  LOG("framebuffer 0 : lié %d, type par défaut %d, glGetError 0x%x", binding == 0, type == GL_FRAMEBUFFER_DEFAULT, glGetError());

  // Another size asked for the window's buffers: the surface has it once the next frame is sent.
  int32_t small[2] = {0}, full[2] = {0};
  int32_t geometry = ANativeWindow_setBuffersGeometry(r->window, 64, 32, 1 /* WINDOW_FORMAT_RGBA_8888 */);
  eglSwapBuffers(display, surface);
  eglQuerySurface(display, surface, EGL_WIDTH, &small[0]);
  eglQuerySurface(display, surface, EGL_HEIGHT, &small[1]);
  ANativeWindow_setBuffersGeometry(r->window, 0, 0, 0);
  eglSwapBuffers(display, surface);
  eglQuerySurface(display, surface, EGL_WIDTH, &full[0]);
  eglQuerySurface(display, surface, EGL_HEIGHT, &full[1]);
  LOG("géométrie %d : surface de %dx%d, puis celle de la fenêtre %d, glGetError 0x%x", geometry, small[0], small[1],
      full[0] == width && full[1] == height, glGetError());

  // A texture of 2x2 texels as an attachment, enlarged to the lower left of the window; its
  // framebuffer is deleted while bound, which binds framebuffer 0 again.
  static const uint8_t texels[16] = {255, 0, 0, 255, 0, 255, 0, 255, 0, 0, 255, 255, 255, 255, 255, 255};
  unsigned texture = 0, framebuffer = 0;
  glGenTextures(1, &texture);
  glBindTexture(GL_TEXTURE_2D, texture);
  glTexImage2D(GL_TEXTURE_2D, 0, GL_RGBA, 2, 2, 0, GL_RGBA, GL_UNSIGNED_BYTE, texels);
  glGenFramebuffers(1, &framebuffer);

  read_surface_texture();
  unsigned p = program(kFragment);
  glUseProgram(p);
  const int color = glGetUniformLocation(p, "color"), size = glGetUniformLocation(p, "size");
  const int transform = glGetUniformLocation(p, "transform"), round_point = glGetUniformLocation(p, "round_point");
  static const float identity[16] = {1, 0, 0, 0, 0, 1, 0, 0, 0, 0, 1, 0, 0, 0, 0, 1};
  static const float moved[16] = {0.5f, 0, 0, 0, 0, 0.5f, 0, 0, 0, 0, 1, 0, 0.5f, 0.5f, 0, 1};
  static const float triangle[] = {-1, -1, 1, -1, 0, 1};
  static const float point[] = {-0.5f, 0.5f};
  glEnableVertexAttribArray(0);

  eglSwapInterval(display, 1);
  const int frames = 20;
  int swapped = 0;
  uint8_t pixel[4] = {0};
  const long start = millis();
  for (int i = 0; i < frames; ++i) {
    glViewport(0, 0, width, height);
    glClearColor(0.0f, 0.2f, 0.4f, 1.0f);
    clear(GL_COLOR_BUFFER_BIT | GL_DEPTH_BUFFER_BIT);
    // Upper right: a yellow triangle, moved by a matrix, from vertices of the client.
    glUniformMatrix4fv(transform, 1, 0, moved);
    glUniform4f(color, 1.0f, 1.0f, 0.0f, 1.0f);
    glUniform1f(round_point, 0.0f);
    glVertexAttribPointer(0, 2, GL_FLOAT, 0, 0, triangle);
    glDrawArrays(GL_TRIANGLES, 0, 3);
    // Upper left: a round magenta point of 200 pixels.
    glUniformMatrix4fv(transform, 1, 0, identity);
    glUniform4f(color, 1.0f, 0.0f, 1.0f, 1.0f);
    glUniform1f(size, 200.0f);
    glUniform1f(round_point, 1.0f);
    glVertexAttribPointer(0, 2, GL_FLOAT, 0, 0, point);
    glDrawArrays(GL_POINTS, 0, 1);
    // Lower left: the four texels.
    glBindFramebuffer(GL_READ_FRAMEBUFFER, framebuffer);
    glFramebufferTexture2D(GL_READ_FRAMEBUFFER, GL_COLOR_ATTACHMENT0, GL_TEXTURE_2D, texture, 0);
    if (i == 0) LOG("texture attachée : complète %d", glCheckFramebufferStatus(GL_READ_FRAMEBUFFER) == GL_FRAMEBUFFER_COMPLETE);
    glBlitFramebuffer(0, 0, 2, 2, 0, 0, width / 2, height / 2, GL_COLOR_BUFFER_BIT, GL_NEAREST);
    if (i == frames - 1) {
      glDeleteFramebuffers(1, &framebuffer);
    } else {
      glBindFramebuffer(GL_READ_FRAMEBUFFER, 0);
    }
    glReadPixels(width / 8, height / 8, 1, 1, GL_RGBA, GL_UNSIGNED_BYTE, pixel);
    glInvalidateFramebuffer(GL_FRAMEBUFFER, 1, &depth);
    swapped += (int)eglSwapBuffers(display, surface);
  }
  const long elapsed = millis() - start;
  // At 60 images per second, the last of 20 leaves 19 periods after the first.
  LOG("%d images échangées, au rythme de l'écran %d ; pixel relu %02X%02X%02X%02X, glGetError 0x%x", swapped,
      elapsed >= 300, pixel[0], pixel[1], pixel[2], pixel[3], glGetError());
  wait_for_stop(r);
  eglMakeCurrent(display, 0, 0, 0);
  LOG("fin du fil OpenGL : surface détruite %d, contexte détruit %d", eglDestroySurface(display, surface),
      eglDestroyContext(display, context));
  return 0;
}

static void* draw_pixels(void* arg) {
  Renderer* r = arg;
  const int32_t width = ANativeWindow_getWidth(r->window), height = ANativeWindow_getHeight(r->window);
  int32_t set = ANativeWindow_setBuffersGeometry(r->window, 4, 2, 4 /* WINDOW_FORMAT_RGB_565 */);
  ANativeWindow_Buffer b = {0};
  ARect dirty = {0, 0, 1, 1};
  int32_t locked = ANativeWindow_lock(r->window, &b, &dirty), again = ANativeWindow_lock(r->window, &b, 0);
  LOG("ANativeWindow : %d pixels de large, géométrie %d, tampon %dx%d pas %d format %d, zone %d,%d,%d,%d, verrou %d puis %d",
      width, set, b.width, b.height, b.stride, b.format, dirty.left, dirty.top, dirty.right, dirty.bottom, locked, again);
  static const uint16_t colors[8] = {0xF800, 0x07E0, 0x001F, 0xFFFF, 0x0000, 0xFFE0, 0xF81F, 0x07FF};
  uint16_t* pixels = b.bits;
  if (locked == 0) {
    for (int y = 0; y < 2; ++y) {
      for (int x = 0; x < 4; ++x) pixels[y * b.stride + x] = colors[y * 4 + x];
    }
  }
  int32_t posted = ANativeWindow_unlockAndPost(r->window), twice = ANativeWindow_unlockAndPost(r->window);
  LOG("ANativeWindow : envoyé %d puis %d, format %d, hauteur d'origine rendue %d", posted, twice,
      ANativeWindow_getFormat(r->window),
      ANativeWindow_setBuffersGeometry(r->window, 0, 0, 0) == 0 && ANativeWindow_getHeight(r->window) == height);
  pthread_mutex_lock(&g_lock);
  g_pixels_sent = 1;
  pthread_cond_broadcast(&g_changed);
  pthread_mutex_unlock(&g_lock);
  wait_for_stop(r);
  return 0;
}

void Java_com_anyandroid_samples_glnative_MainActivity_start(JNIEnv* env, jobject cls, jobject surface, jboolean gl) {
  (void)cls;
  Renderer* r = &g_renderers[gl ? 0 : 1];
  r->window = ANativeWindow_fromSurface(env, surface);
  ANativeWindow* same = ANativeWindow_fromSurface(env, surface);
  if (gl) g_texture = surface_texture(env);
  if (gl) LOG("fenêtre obtenue %d, la même %d, sans Surface %d", r->window != 0, same == r->window, ANativeWindow_fromSurface(env, 0) == 0);
  ANativeWindow_release(same);
  r->gl = gl;
  r->running = 1;
  pthread_create(&r->thread, 0, gl ? draw_gl : draw_pixels, r);
}

void Java_com_anyandroid_samples_glnative_MainActivity_stop(JNIEnv* env, jobject cls, jboolean gl) {
  (void)env, (void)cls;
  Renderer* r = &g_renderers[gl ? 0 : 1];
  pthread_mutex_lock(&g_lock);
  r->running = 0;
  pthread_cond_broadcast(&g_changed);
  pthread_mutex_unlock(&g_lock);
  pthread_join(r->thread, 0);
  ANativeWindow_release(r->window);
  r->window = 0;
}
