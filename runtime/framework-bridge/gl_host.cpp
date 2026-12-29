// OpenGL ES over the driver's desktop OpenGL (ADR-014): contexts, offscreen surfaces and the
// thread that reads their images. See gl_host.h.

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
#include <limits>
#include <map>
#include <memory>
#include <mutex>
#include <string>
#include <thread>
#include <utility>
#include <vector>

#include "common/clock.h"
#include "framework-bridge/egl_image.h"
#include "framework-bridge/internal.h"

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
                   kUnsignedByte = 0x1401, kReadFramebuffer = 0x8CA8, kReadFramebufferBinding = 0x8CAA,
                   kColorBufferBit = 0x4000, kNearest = 0x2600, kSyncGpuCommandsComplete = 0x9117,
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
using BlitFramebuffer = void(WINAPI*)(int, int, int, int, int, int, int, int, unsigned, unsigned);
using FenceSync = void*(WINAPI*)(unsigned, unsigned);
using WaitSync = void(WINAPI*)(void*, unsigned, uint64_t);
using DeleteSync = void(WINAPI*)(void*);
using Flush = void(WINAPI*)();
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

template <typename F>
F fn(const char* name) {
  return reinterpret_cast<F>(raw_proc(name));
}

// As many buffers as a window of Android usually has: one drawn into, two on their way.
constexpr int kColorBuffers = 3;

// The colour buffers of a surface besides the one drawn into, and its images on their way: shared
// with the reader, which may still have some when the surface is resized or gone.
struct Swaps {
  std::mutex lock;
  std::condition_variable changed;
  std::vector<unsigned> free;  // read, ready to be drawn into again, the oldest first
  int made = 0;                // the buffers of this generation, the one drawn into included
  uint64_t generation = 0;     // one per size and context: the reader gives the buffers of a past one up
  int pending = 0;             // images not delivered yet
};

// OpenGL objects nobody uses any more, deleted when their context is current next, and nowhere else: with the
// reader deleting renderbuffers while the application's thread made others, images drawn after a resize were stale, empty or
// overwritten by the next (measured; it is as if the driver gave the name deleted before the deletion was done).
struct Trash {
  std::mutex lock;
  std::vector<unsigned> framebuffers, renderbuffers;
};

// Reads the images of a context's surfaces on a thread of its own, in a context that shares its
// objects, and delivers them.
class Reader {
 public:
  struct Job {
    std::shared_ptr<Swaps> swaps;
    unsigned color = 0;
    uint64_t generation = 0;
    void* fence = nullptr;  // signalled once the image is drawn
    int32_t width = 0, height = 0;
    Deliver deliver;
    std::weak_ptr<Trash> trash;  // of the context that made `color`
  };

  // For the context `share`, current here. Null when the driver refuses one more.
  static std::shared_ptr<Reader> start(HGLRC share) {
    auto r = std::make_shared<Reader>();
    HWND window = WindowThread::get().make();
    r->dc_ = window ? prepare_dc(window) : nullptr;
    auto create = fn<CreateContextAttribs>("wglCreateContextAttribsARB");
    const int attribs[] = {kWglContextMajor, 4, kWglContextMinor, 3, kWglContextProfileMask, kWglCompatibilityProfile, 0};
    r->rc_ = r->dc_ && create ? create(r->dc_, share, attribs) : nullptr;
    if (!r->rc_) return nullptr;
    std::thread([r] { r->run(); }).detach();  // the thread owns the context, and may outlive `share`
    std::unique_lock<std::mutex> guard(r->lock_);
    r->changed_.wait(guard, [&] { return r->state_ != State::kStarting; });
    return r->state_ == State::kReady ? r : nullptr;
  }

  void add(Job job) {
    std::lock_guard<std::mutex> guard(lock_);
    jobs_.push_back(std::move(job));
    changed_.notify_all();
  }

  // The thread ends once what it has is delivered.
  void stop() {
    std::lock_guard<std::mutex> guard(lock_);
    stopped_ = true;
    changed_.notify_all();
  }

 private:
  enum class State { kStarting, kReady, kFailed };

  void run() {
    const bool current = wglMakeCurrent(dc_, rc_) != 0;
    const bool ready = current && load();
    {
      std::lock_guard<std::mutex> guard(lock_);
      state_ = ready ? State::kReady : State::kFailed;
    }
    changed_.notify_all();
    while (ready) {
      Job job;
      {
        std::unique_lock<std::mutex> guard(lock_);
        changed_.wait(guard, [&] { return stopped_ || !jobs_.empty(); });
        if (jobs_.empty()) break;
        job = std::move(jobs_.front());
        jobs_.pop_front();
      }
      serve(job);
    }
    if (current) wglMakeCurrent(nullptr, nullptr);
    wglDeleteContext(rc_);
  }

  bool load() {
    wait_sync_ = fn<WaitSync>("glWaitSync");
    delete_sync_ = fn<DeleteSync>("glDeleteSync");
    bind_framebuffer_ = fn<BindObject>("glBindFramebuffer");
    bind_renderbuffer_ = fn<BindObject>("glBindRenderbuffer");
    attach_ = fn<FramebufferRenderbuffer>("glFramebufferRenderbuffer");
    storage_ = fn<RenderbufferStorage>("glRenderbufferStorage");
    blit_ = fn<BlitFramebuffer>("glBlitFramebuffer");
    read_pixels_ = fn<ReadPixels>("glReadPixels");
    delete_renderbuffers_ = fn<DeleteObjects>("glDeleteRenderbuffers");
    auto gen_framebuffers = fn<GenObjects>("glGenFramebuffers");
    auto gen_renderbuffers = fn<GenObjects>("glGenRenderbuffers");
    if (!wait_sync_ || !delete_sync_ || !bind_framebuffer_ || !bind_renderbuffer_ || !attach_ || !storage_ || !blit_ ||
        !read_pixels_ || !delete_renderbuffers_ || !gen_framebuffers || !gen_renderbuffers) {
      return false;
    }
    gen_framebuffers(1, &source_);
    gen_framebuffers(1, &upright_);
    gen_renderbuffers(1, &upright_color_);
    return true;
  }

  void serve(Job& job) {
    const int64_t start = clock::monotonic_nanos();
    std::shared_ptr<PixelBuffer> pixels = read(job);
    const int64_t took = clock::monotonic_nanos() - start;
    Swaps& s = *job.swaps;
    bool past = false;
    {
      std::lock_guard<std::mutex> guard(s.lock);
      past = job.generation != s.generation;
      if (!past) s.free.push_back(job.color);
    }
    s.changed.notify_all();
    if (past) {
      if (const auto trash = job.trash.lock()) {
        std::lock_guard<std::mutex> guard(trash->lock);
        trash->renderbuffers.push_back(job.color);
      } else {
        delete_renderbuffers_(1, &job.color);
      }
    }
    try {
      job.deliver(std::move(pixels), job.width, job.height, took);
    } catch (...) {  // a Java listener's exception, or the end of the runtime: no caller to give it to
    }
    job.deliver = nullptr;
    {
      std::lock_guard<std::mutex> guard(s.lock);
      --s.pending;
    }
    s.changed.notify_all();
  }

  std::shared_ptr<PixelBuffer> read(const Job& job) {
    const int32_t w = job.width, h = job.height;
    wait_sync_(job.fence, 0, std::numeric_limits<uint64_t>::max() /* GL_TIMEOUT_IGNORED */);
    delete_sync_(job.fence);
    // GL's first row is the bottom one: the driver turns the image over.
    bind_framebuffer_(kReadFramebuffer, source_);
    attach_(kReadFramebuffer, kColorAttachment0, kRenderbuffer, job.color);
    bind_framebuffer_(kDrawFramebuffer, upright_);
    if (w != width_ || h != height_) {
      bind_renderbuffer_(kRenderbuffer, upright_color_);
      storage_(kRenderbuffer, kRgba8, w, h);
      attach_(kDrawFramebuffer, kColorAttachment0, kRenderbuffer, upright_color_);
      width_ = w, height_ = h;
    }
    blit_(0, 0, w, h, 0, h, w, 0, kColorBufferBit, kNearest);
    attach_(kReadFramebuffer, kColorAttachment0, kRenderbuffer, 0);
    bind_framebuffer_(kReadFramebuffer, upright_);
    std::shared_ptr<PixelBuffer> out = buffers_.take(size_t(w) * size_t(h));
    read_pixels_(0, 0, w, h, kRgba, kUnsignedByte, out->data.data());
    return out;
  }

  HDC dc_ = nullptr;
  HGLRC rc_ = nullptr;
  std::mutex lock_;
  std::condition_variable changed_;
  State state_ = State::kStarting;
  bool stopped_ = false;
  std::deque<Job> jobs_;

  // The thread's own.
  WaitSync wait_sync_ = nullptr;
  DeleteSync delete_sync_ = nullptr;
  BindObject bind_framebuffer_ = nullptr, bind_renderbuffer_ = nullptr;
  FramebufferRenderbuffer attach_ = nullptr;
  RenderbufferStorage storage_ = nullptr;
  BlitFramebuffer blit_ = nullptr;
  ReadPixels read_pixels_ = nullptr;
  DeleteObjects delete_renderbuffers_ = nullptr;
  unsigned source_ = 0, upright_ = 0, upright_color_ = 0;
  int32_t width_ = 0, height_ = 0;  // of upright_color_
  PixelBufferPool buffers_;
};

}  // namespace

struct Context {
  uint64_t id = 0;  // never used twice
  int32_t es_version = 2;
  HWND window = nullptr;
  HDC dc = nullptr;
  HGLRC rc = nullptr;
  unsigned window_fbo = 0;  // what the application's framebuffer 0 was last, 0 when that one is gone
  bool has_boxes = false;    // its first surface has given its viewport and scissor box
  std::shared_ptr<Reader> reader;  // from the first eglSwapBuffers on
  std::shared_ptr<Trash> trash = std::make_shared<Trash>();
  std::shared_ptr<ImageTextures> images;  // its share group's
  ~Context() {
    if (reader) reader->stop();
    if (rc) wglDeleteContext(rc);
  }
};

struct Surface {
  int32_t width = 0, height = 0;
  bool depth_stencil = false;
  // The framebuffer and its renderbuffers in the context that made them (FBOs are not shared).
  uint64_t owner = 0;  // that context's id
  std::weak_ptr<Trash> trash;  // and where its objects end
  unsigned fbo = 0, color = 0, depth = 0;
  std::shared_ptr<Swaps> swaps = std::make_shared<Swaps>();

  Surface() = default;
  Surface(const Surface&) = delete;
  Surface& operator=(const Surface&) = delete;
  ~Surface() { drop_buffers(); }

  // Gives its OpenGL objects up; the reader does so with the buffers it still has to read.
  void drop_buffers() {
    std::vector<unsigned> buffers;
    {
      std::lock_guard<std::mutex> guard(swaps->lock);
      ++swaps->generation;
      buffers.swap(swaps->free);
      swaps->made = 0;
    }
    if (color) buffers.push_back(color);
    if (depth) buffers.push_back(depth);
    if (auto t = trash.lock()) {
      std::lock_guard<std::mutex> guard(t->lock);
      if (fbo) t->framebuffers.push_back(fbo);
      t->renderbuffers.insert(t->renderbuffers.end(), buffers.begin(), buffers.end());
    }
    owner = 0;
    fbo = color = depth = 0;
  }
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

int integer(unsigned name) {
  int v = 0;
  if (auto get = fn<GetIntegerv>("glGetIntegerv")) get(name, &v);
  return v;
}

// Deletes what the current context's surfaces gave up.
void empty_trash() {
  std::vector<unsigned> framebuffers, renderbuffers;
  {
    std::lock_guard<std::mutex> guard(t_context->trash->lock);
    framebuffers.swap(t_context->trash->framebuffers);
    renderbuffers.swap(t_context->trash->renderbuffers);
  }
  // The driver then binds its framebuffer 0 where one of them was, and may give its name again.
  if (std::count(framebuffers.begin(), framebuffers.end(), t_context->window_fbo) > 0) t_context->window_fbo = 0;
  if (!framebuffers.empty()) {
    if (auto remove = fn<DeleteObjects>("glDeleteFramebuffers")) remove(int(framebuffers.size()), framebuffers.data());
  }
  if (!renderbuffers.empty()) {
    if (auto remove = fn<DeleteObjects>("glDeleteRenderbuffers")) remove(int(renderbuffers.size()), renderbuffers.data());
  }
}

// The surface's framebuffer in the current context, (re)made when another context owns it. The
// application's bindings are left as they were.
void ensure_framebuffer(Surface& s) {
  const Context* c = t_context.get();
  if (s.owner == c->id && s.fbo) return;
  s.drop_buffers();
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
  s.trash = c->trash;
  {
    std::lock_guard<std::mutex> guard(s.swaps->lock);
    s.swaps->made = 1;
  }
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
  c->images = share ? share->images : make_image_textures();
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
  s.drop_buffers();  // remade now, or at the next make_current
  if (t_surface.get() == &s && t_context) {
    ensure_framebuffer(s);
    bind_window_framebuffer(s.fbo);
  }
  if (t_context) empty_trash();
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
    const bool first = !std::exchange(c->has_boxes, true);
    ensure_framebuffer(*draw);
    bind_window_framebuffer(draw->fbo);
    if (first) {
      for (const char* name : {"glViewport", "glScissor"}) {
        if (auto set = fn<SetBox>(name)) set(0, 0, draw->width, draw->height);
      }
    }
  }
  empty_trash();
  return true;
}

std::shared_ptr<Context> current_context() { return t_context; }
std::shared_ptr<Surface> current_surface() { return t_surface; }
int32_t context_version() { return t_context ? t_context->es_version : 0; }
ImageTextures* image_textures() { return t_context ? t_context->images.get() : nullptr; }

bool swap(Surface& s, Deliver deliver) {
  if (!t_context || s.owner != t_context->id || !s.fbo) return false;
  Context& c = *t_context;
  auto fence_sync = fn<FenceSync>("glFenceSync");
  auto flush = fn<Flush>("glFlush");
  auto gen_rb = fn<GenObjects>("glGenRenderbuffers");
  auto bind_rb = fn<BindObject>("glBindRenderbuffer");
  auto storage = fn<RenderbufferStorage>("glRenderbufferStorage");
  auto bind_fb = fn<BindObject>("glBindFramebuffer");
  auto attach = fn<FramebufferRenderbuffer>("glFramebufferRenderbuffer");
  if (!fence_sync || !flush || !gen_rb || !bind_rb || !storage || !bind_fb || !attach) return false;
  if (!c.reader && !(c.reader = Reader::start(c.rc))) return false;
  empty_trash();
  void* fence = fence_sync(kSyncGpuCommandsComplete, 0);
  if (!fence) return false;
  flush();  // or the reader could wait for commands never sent to the driver
  Swaps& swaps = *s.swaps;
  uint64_t generation = 0;
  {
    std::lock_guard<std::mutex> guard(swaps.lock);
    ++swaps.pending;
    generation = swaps.generation;
  }
  c.reader->add({s.swaps, s.color, generation, fence, s.width, s.height, std::move(deliver), c.trash});
  // The buffer of the next image.
  s.color = 0;
  {
    std::unique_lock<std::mutex> guard(swaps.lock);
    swaps.changed.wait(guard, [&] { return !swaps.free.empty() || swaps.made < kColorBuffers; });
    if (swaps.free.empty()) {
      ++swaps.made;
    } else {
      s.color = swaps.free.front();
      swaps.free.erase(swaps.free.begin());
    }
  }
  if (!s.color) {
    const unsigned renderbuffer = unsigned(integer(kRenderbufferBinding));
    gen_rb(1, &s.color);
    bind_rb(kRenderbuffer, s.color);
    storage(kRenderbuffer, kRgba8, s.width, s.height);
    bind_rb(kRenderbuffer, renderbuffer);
  }
  const unsigned framebuffer = unsigned(integer(kDrawFramebufferBinding));
  if (framebuffer != s.fbo) bind_fb(kDrawFramebuffer, s.fbo);
  attach(kDrawFramebuffer, kColorAttachment0, kRenderbuffer, s.color);
  if (framebuffer != s.fbo) bind_fb(kDrawFramebuffer, framebuffer);
  return true;
}

void finish(Surface& s) {
  std::unique_lock<std::mutex> guard(s.swaps->lock);
  s.swaps->changed.wait(guard, [&] { return s.swaps->pending == 0; });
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
ImageTextures* image_textures() { return nullptr; }
bool swap(Surface&, Deliver) { return false; }
void finish(Surface&) {}
void* proc(const char*) { return nullptr; }
uint32_t default_framebuffer() { return 0; }
#endif

}  // namespace aa::bridge::gl
