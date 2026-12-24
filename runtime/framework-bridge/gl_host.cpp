// OpenGL ES over the driver's desktop OpenGL (ADR-014): contexts, offscreen surfaces and their
// read-back. See gl_host.h.

#include "framework-bridge/gl_host.h"

#include <algorithm>
#include <atomic>
#include <condition_variable>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <deque>
#include <functional>
#include <map>
#include <memory>
#include <mutex>
#include <string>
#include <thread>
#include <vector>

#ifdef _WIN32
#include <windows.h>
#endif

namespace aa::bridge::gl {

#ifdef _WIN32
namespace {

// The few GL and WGL constants used here (glcorearb.h, wglext.h).
constexpr unsigned kVersion = 0x1F02, kRenderer = 0x1F01, kRenderbuffer = 0x8D41,
                   kRgba8 = 0x8058, kDepth24Stencil8 = 0x88F0, kColorAttachment0 = 0x8CE0,
                   kDepthStencilAttachment = 0x821A, kRgba = 0x1908,
                   kUnsignedByte = 0x1401, kPackAlignment = 0x0D05, kReadFramebuffer = 0x8CA8,
                   kReadFramebufferBinding = 0x8CAA, kPixelPackBufferBinding = 0x88ED, kPixelPackBuffer = 0x88EB,
                   kDrawFramebuffer = 0x8CA9, kDrawFramebufferBinding = 0x8CA6, kRenderbufferBinding = 0x8CA7,
                   kProgramPointSize = 0x8642, kPointSprite = 0x8861, kFramebufferSrgb = 0x8DB9,
                   kCubeMapSeamless = 0x884F;
constexpr int kWglContextMajor = 0x2091, kWglContextMinor = 0x2092, kWglContextProfileMask = 0x9126,
              kWglCompatibilityProfile = 0x2;

using GetString = const unsigned char*(WINAPI*)(unsigned);
using GenObjects = void(WINAPI*)(int, unsigned*);
using BindObject = void(WINAPI*)(unsigned, unsigned);
using RenderbufferStorage = void(WINAPI*)(unsigned, unsigned, int, int);
using FramebufferRenderbuffer = void(WINAPI*)(unsigned, unsigned, unsigned, unsigned);
using DeleteObjects = void(WINAPI*)(int, const unsigned*);
using ReadPixels = void(WINAPI*)(int, int, int, int, unsigned, unsigned, void*);
using PixelStorei = void(WINAPI*)(unsigned, int);
using GetIntegerv = void(WINAPI*)(unsigned, int*);
using SetCapability = void(WINAPI*)(unsigned);
using SetBox = void(WINAPI*)(int, int, int, int);
using CreateContextAttribs = HGLRC(WINAPI*)(HDC, HGLRC, const int*);

HMODULE opengl32() {
  static HMODULE m = LoadLibraryW(L"opengl32.dll");
  return m;
}

void* raw_proc(const char* name) {
  void* p = reinterpret_cast<void*>(wglGetProcAddress(name));
  // wglGetProcAddress answers 0, 1, 2, 3 or -1 for a function it does not have.
  auto v = reinterpret_cast<intptr_t>(p);
  if (v == 0 || v == 1 || v == 2 || v == 3 || v == -1) p = reinterpret_cast<void*>(GetProcAddress(opengl32(), name));
  return p;
}

// Hidden windows for the contexts, made and served by one thread with a message loop (a window
// of a thread that never reads its messages would block a broadcast).
class WindowThread {
 public:
  static WindowThread& get() {
    static auto* t = new WindowThread;  // never destroyed: the thread outlives main
    return *t;
  }

  HWND make() {
    std::unique_lock<std::mutex> guard(lock_);
    uint64_t ticket = ++requested_;
    PostThreadMessageW(thread_id_, WM_APP, 0, 0);
    done_.wait(guard, [&] { return made_.count(ticket) != 0; });
    HWND w = made_[ticket];
    made_.erase(ticket);
    return w;
  }

 private:
  WindowThread() {
    std::thread([this] { run(); }).detach();
    std::unique_lock<std::mutex> guard(lock_);
    done_.wait(guard, [&] { return thread_id_ != 0; });
  }

  void run() {
    WNDCLASSW wc{};
    wc.style = CS_OWNDC;
    wc.lpfnWndProc = DefWindowProcW;
    wc.hInstance = GetModuleHandleW(nullptr);
    wc.lpszClassName = L"AnyAndroidGL";
    RegisterClassW(&wc);
    MSG msg;
    PeekMessageW(&msg, nullptr, 0, 0, PM_NOREMOVE);  // the thread's message queue
    {
      std::lock_guard<std::mutex> guard(lock_);
      thread_id_ = GetCurrentThreadId();
    }
    done_.notify_all();
    while (GetMessageW(&msg, nullptr, 0, 0) > 0) {
      if (msg.hwnd == nullptr && msg.message == WM_APP) {
        std::lock_guard<std::mutex> guard(lock_);
        while (served_ < requested_) {
          ++served_;
          made_[served_] = CreateWindowExW(0, L"AnyAndroidGL", L"AnyAndroid GL", WS_POPUP, 0, 0, 16, 16, nullptr,
                                           nullptr, GetModuleHandleW(nullptr), nullptr);
        }
        done_.notify_all();
        continue;
      }
      TranslateMessage(&msg);
      DispatchMessageW(&msg);
    }
  }

  std::mutex lock_;
  std::condition_variable done_;
  DWORD thread_id_ = 0;
  uint64_t requested_ = 0, served_ = 0;
  std::map<uint64_t, HWND> made_;
};

// A device context with an RGBA8 double-buffered pixel format for OpenGL.
HDC prepare_dc(HWND window) {
  HDC dc = GetDC(window);
  PIXELFORMATDESCRIPTOR pfd{};
  pfd.nSize = sizeof pfd;
  pfd.nVersion = 1;
  pfd.dwFlags = PFD_DRAW_TO_WINDOW | PFD_SUPPORT_OPENGL | PFD_DOUBLEBUFFER;
  pfd.iPixelType = PFD_TYPE_RGBA;
  pfd.cColorBits = 32;
  pfd.cAlphaBits = 8;
  pfd.cDepthBits = 24;
  pfd.cStencilBits = 8;
  int format = ChoosePixelFormat(dc, &pfd);
  if (format == 0 || !SetPixelFormat(dc, format, &pfd)) return nullptr;
  return dc;
}

}  // namespace

struct Context {
  uint64_t id = 0;  // never used twice
  int32_t es_version = 2;
  HWND window = nullptr;
  HDC dc = nullptr;
  HGLRC rc = nullptr;
  unsigned window_fbo = 0;  // what the application's framebuffer 0 was last, 0 before any surface
  ~Context() {
    if (rc) wglDeleteContext(rc);
  }
};

struct Surface {
  int32_t width = 0, height = 0;
  bool depth_stencil = false;
  // The framebuffer and its renderbuffers in the context that made them (FBOs are not shared).
  uint64_t owner = 0;  // that context's id
  unsigned fbo = 0, color = 0, depth = 0;
};

namespace {

thread_local std::shared_ptr<Context> t_context;
thread_local std::shared_ptr<Surface> t_surface;

// A bare context on a new hidden window, to find wglCreateContextAttribsARB and the version.
struct Probe {
  bool ok = false;
  std::string why;
};

Probe probe_driver() {
  Probe p;
  if (const char* no = std::getenv("AA_NO_GPU"); no && *no && std::strcmp(no, "0") != 0) {
    p.why = "AA_NO_GPU";
    return p;
  }
  HWND w = WindowThread::get().make();
  HDC dc = w ? prepare_dc(w) : nullptr;
  if (!dc) {
    p.why = "pas de format de pixels OpenGL";
    return p;
  }
  HGLRC rc = wglCreateContext(dc);
  if (!rc || !wglMakeCurrent(dc, rc)) {
    p.why = "wglCreateContext refusé";
    if (rc) wglDeleteContext(rc);
    return p;
  }
  auto get_string = reinterpret_cast<GetString>(raw_proc("glGetString"));
  const char* version = get_string ? reinterpret_cast<const char*>(get_string(kVersion)) : nullptr;
  const char* renderer = get_string ? reinterpret_cast<const char*>(get_string(kRenderer)) : nullptr;
  int major = 0, minor = 0;
  if (version) std::sscanf(version, "%d.%d", &major, &minor);
  bool attribs = raw_proc("wglCreateContextAttribsARB") != nullptr;
  wglMakeCurrent(nullptr, nullptr);
  wglDeleteContext(rc);
  if (renderer && std::strstr(renderer, "GDI Generic")) {
    p.why = "OpenGL 1.1 de GDI seulement (pas de pilote)";
  } else if (major * 10 + minor < 43) {
    p.why = std::string("OpenGL ") + (version ? version : "?") + " < 4.3";
  } else if (!attribs) {
    p.why = "wglCreateContextAttribsARB absent";
  } else {
    p.ok = true;
  }
  return p;
}

const Probe& driver() {
  static const Probe p = probe_driver();
  return p;
}

template <typename F>
F fn(const char* name) {
  return reinterpret_cast<F>(raw_proc(name));
}

int integer(unsigned name) {
  int v = 0;
  if (auto get = fn<GetIntegerv>("glGetIntegerv")) get(name, &v);
  return v;
}

// The surface's framebuffer in the current context, (re)made when another context owns it. The
// application's bindings are left as they were.
void ensure_framebuffer(Surface& s) {
  const Context* c = t_context.get();
  if (s.owner == c->id && s.fbo) return;
  auto gen_fb = fn<GenObjects>("glGenFramebuffers");
  auto gen_rb = fn<GenObjects>("glGenRenderbuffers");
  auto bind_rb = fn<BindObject>("glBindRenderbuffer");
  auto storage = fn<RenderbufferStorage>("glRenderbufferStorage");
  auto bind_fb = fn<BindObject>("glBindFramebuffer");
  auto attach = fn<FramebufferRenderbuffer>("glFramebufferRenderbuffer");
  if (!gen_fb || !gen_rb || !bind_rb || !storage || !bind_fb || !attach) return;
  const unsigned renderbuffer = unsigned(integer(kRenderbufferBinding));
  const unsigned framebuffer = unsigned(integer(kDrawFramebufferBinding));
  s.owner = c->id;
  s.depth = 0;
  gen_fb(1, &s.fbo);
  gen_rb(1, &s.color);
  bind_rb(kRenderbuffer, s.color);
  storage(kRenderbuffer, kRgba8, s.width, s.height);
  if (s.depth_stencil) {
    gen_rb(1, &s.depth);
    bind_rb(kRenderbuffer, s.depth);
    storage(kRenderbuffer, kDepth24Stencil8, s.width, s.height);
  }
  bind_fb(kDrawFramebuffer, s.fbo);
  attach(kDrawFramebuffer, kColorAttachment0, kRenderbuffer, s.color);
  if (s.depth) attach(kDrawFramebuffer, kDepthStencilAttachment, kRenderbuffer, s.depth);
  bind_rb(kRenderbuffer, renderbuffer);
  bind_fb(kDrawFramebuffer, framebuffer);
}

// The current surface's framebuffer where the application has its framebuffer 0 bound.
void bind_window_framebuffer(unsigned fbo) {
  auto bind = fn<BindObject>("glBindFramebuffer");
  if (!bind) return;
  Context& c = *t_context;
  const unsigned draw = unsigned(integer(kDrawFramebufferBinding)), read = unsigned(integer(kReadFramebufferBinding));
  if (draw == 0 || draw == c.window_fbo) bind(kDrawFramebuffer, fbo);
  if (read == 0 || read == c.window_fbo) bind(kReadFramebuffer, fbo);
  c.window_fbo = fbo;
}

// State desktop OpenGL turns off where OpenGL ES has it always on: gl_PointSize and gl_PointCoord,
// the conversion to an sRGB attachment, filtering across the faces of a cube map (ES 3.0).
void enable_es_state(int32_t es_version) {
  auto enable = fn<SetCapability>("glEnable");
  if (!enable || es_version < 2) return;
  enable(kProgramPointSize);
  enable(kPointSprite);
  enable(kFramebufferSrgb);
  if (es_version >= 3) enable(kCubeMapSeamless);
}

}  // namespace

bool available(std::string* why) {
  const Probe& p = driver();
  if (why) *why = p.why;
  return p.ok;
}

std::shared_ptr<Context> create_context(const std::shared_ptr<Context>& share, int32_t es_version) {
  if (!available()) return nullptr;
  auto c = std::make_shared<Context>();
  c->window = WindowThread::get().make();
  c->dc = c->window ? prepare_dc(c->window) : nullptr;
  if (!c->dc) return nullptr;
  // A bare context first, current for a moment, gives wglCreateContextAttribsARB.
  HGLRC bare = wglCreateContext(c->dc);
  if (!bare) return nullptr;
  HDC previous_dc = wglGetCurrentDC();
  HGLRC previous_rc = wglGetCurrentContext();
  wglMakeCurrent(c->dc, bare);
  auto create = fn<CreateContextAttribs>("wglCreateContextAttribsARB");
  const int attribs[] = {kWglContextMajor, 4, kWglContextMinor, 3, kWglContextProfileMask, kWglCompatibilityProfile, 0};
  c->rc = create ? create(c->dc, share ? share->rc : nullptr, attribs) : nullptr;
  if (c->rc && wglMakeCurrent(c->dc, c->rc)) enable_es_state(es_version);
  wglMakeCurrent(previous_dc, previous_rc);
  wglDeleteContext(bare);
  if (!c->rc) return nullptr;
  static std::atomic<uint64_t> ids{0};
  c->id = ++ids;
  c->es_version = es_version;  // 4.3's compatibility profile serves GLES 1.1, 2.0 and 3.0 alike
  return c;
}

std::shared_ptr<Surface> create_surface(int32_t width, int32_t height, bool depth_stencil) {
  auto s = std::make_shared<Surface>();
  s->width = std::max(1, width), s->height = std::max(1, height);
  s->depth_stencil = depth_stencil;
  return s;
}

void resize_surface(Surface& s, int32_t width, int32_t height) {
  width = std::max(1, width), height = std::max(1, height);
  if (s.width == width && s.height == height) return;
  s.width = width, s.height = height;
  const unsigned fbo = s.fbo, buffers[] = {s.color, s.depth};
  const bool here = t_context && s.owner == t_context->id;
  s.owner = 0;  // remade now, or at the next make_current
  s.fbo = s.color = s.depth = 0;
  if (t_surface.get() == &s && t_context) {
    ensure_framebuffer(s);
    bind_window_framebuffer(s.fbo);
  }
  if (here && fbo) {  // in another context, they go with it
    if (auto remove = fn<DeleteObjects>("glDeleteFramebuffers")) remove(1, &fbo);
    if (auto remove = fn<DeleteObjects>("glDeleteRenderbuffers")) remove(2, buffers);
  }
}

int32_t surface_width(const Surface& s) { return s.width; }
int32_t surface_height(const Surface& s) { return s.height; }

bool make_current(const std::shared_ptr<Context>& c, const std::shared_ptr<Surface>& draw) {
  if (!c) {
    wglMakeCurrent(nullptr, nullptr);
    t_context.reset();
    t_surface.reset();
    return true;
  }
  if (!wglMakeCurrent(c->dc, c->rc)) return false;
  t_context = c;
  t_surface = draw;
  if (draw) {
    const bool first = c->window_fbo == 0;
    ensure_framebuffer(*draw);
    bind_window_framebuffer(draw->fbo);
    if (first) {
      for (const char* name : {"glViewport", "glScissor"}) {
        if (auto set = fn<SetBox>(name)) set(0, 0, draw->width, draw->height);
      }
    }
  }
  return true;
}

std::shared_ptr<Context> current_context() { return t_context; }
std::shared_ptr<Surface> current_surface() { return t_surface; }
int32_t context_version() { return t_context ? t_context->es_version : 0; }

std::vector<uint32_t> read_back(Surface& s) {
  std::vector<uint32_t> out(size_t(s.width) * size_t(s.height), 0);
  if (!t_context || s.owner != t_context->id || !s.fbo) return out;
  auto bind_fb = fn<BindObject>("glBindFramebuffer");
  auto read = fn<ReadPixels>("glReadPixels");
  auto store = fn<PixelStorei>("glPixelStorei");
  auto get = fn<GetIntegerv>("glGetIntegerv");
  auto bind_buffer = fn<BindObject>("glBindBuffer");
  if (!bind_fb || !read || !store || !get || !bind_buffer) return out;
  int read_binding = 0, pack_alignment = 4, pack_buffer = 0;
  get(kReadFramebufferBinding, &read_binding);
  get(kPackAlignment, &pack_alignment);
  get(kPixelPackBufferBinding, &pack_buffer);
  bind_fb(kReadFramebuffer, s.fbo);
  store(kPackAlignment, 4);
  if (pack_buffer) bind_buffer(kPixelPackBuffer, 0);
  std::vector<uint32_t> rows(out.size());
  read(0, 0, s.width, s.height, kRgba, kUnsignedByte, rows.data());
  // GL's first row is the bottom one.
  for (int32_t y = 0; y < s.height; ++y) {
    std::memcpy(&out[size_t(y) * size_t(s.width)], &rows[size_t(s.height - 1 - y) * size_t(s.width)],
                size_t(s.width) * 4);
  }
  store(kPackAlignment, pack_alignment);
  if (pack_buffer) bind_buffer(kPixelPackBuffer, unsigned(pack_buffer));
  bind_fb(kReadFramebuffer, unsigned(read_binding));
  return out;
}

void* proc(const char* name) { return raw_proc(name); }

uint32_t default_framebuffer() { return t_surface ? t_surface->fbo : 0; }

#else  // not Windows: no OpenGL driver here

struct Context {};
struct Surface {
  int32_t width = 0, height = 0;
};

bool available(std::string* why) {
  if (why) *why = "pas de Windows";
  return false;
}
std::shared_ptr<Context> create_context(const std::shared_ptr<Context>&, int32_t) { return nullptr; }
std::shared_ptr<Surface> create_surface(int32_t width, int32_t height, bool) {
  auto s = std::make_shared<Surface>();
  s->width = width, s->height = height;
  return s;
}
void resize_surface(Surface& s, int32_t width, int32_t height) { s.width = width, s.height = height; }
int32_t surface_width(const Surface& s) { return s.width; }
int32_t surface_height(const Surface& s) { return s.height; }
bool make_current(const std::shared_ptr<Context>&, const std::shared_ptr<Surface>&) { return false; }
std::shared_ptr<Context> current_context() { return nullptr; }
std::shared_ptr<Surface> current_surface() { return nullptr; }
int32_t context_version() { return 0; }
std::vector<uint32_t> read_back(Surface&) { return {}; }
void* proc(const char*) { return nullptr; }
uint32_t default_framebuffer() { return 0; }
#endif

}  // namespace aa::bridge::gl
