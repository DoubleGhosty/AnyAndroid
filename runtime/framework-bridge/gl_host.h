#pragma once
// OpenGL ES over the driver's desktop OpenGL (ADR-014): the host side of EGL. A context is a WGL
// context of OpenGL 4.3 or later (compatibility profile, whose ARB_ES2/ES3_compatibility accept
// GLES shaders as they are) made on its own hidden window; a surface is a framebuffer object of
// that context, whose image eglSwapBuffers reads back for Android's compositor.

#include <cstdint>
#include <memory>
#include <string>
#include <vector>

namespace aa::bridge::gl {

// Whether this Windows has a hardware OpenGL driver of 4.3 or later (not GDI's 1.1), and why not.
bool available(std::string* why = nullptr);

struct Context;
struct Surface;

// A context sharing objects with `share` (null: none). Null without a driver.
std::shared_ptr<Context> create_context(const std::shared_ptr<Context>& share, int32_t es_version);

// An offscreen surface: RGBA8 colour, depth 24 and stencil 8 when asked.
std::shared_ptr<Surface> create_surface(int32_t width, int32_t height, bool depth_stencil);
void resize_surface(Surface& s, int32_t width, int32_t height);
int32_t surface_width(const Surface& s);
int32_t surface_height(const Surface& s);

// eglMakeCurrent on the calling thread: the surface's FBO becomes the application's framebuffer 0
// (bound where 0 was; a framebuffer of the application's stays bound). The first surface of a
// context gives its viewport and scissor box. Null context: none current.
bool make_current(const std::shared_ptr<Context>& c, const std::shared_ptr<Surface>& draw);
std::shared_ptr<Context> current_context();
std::shared_ptr<Surface> current_surface();
// The current context's EGL_CONTEXT_CLIENT_VERSION (1, 2 or 3); 0 without one.
int32_t context_version();

// The surface's image, top row first, in RGBA bytes (Skia's N32 in this build, as the compositor's
// buffers hold it), premultiplied as GL leaves it.
std::vector<uint32_t> read_back(Surface& s);

// A GL entry point of the driver (opengl32 for 1.1, wglGetProcAddress beyond); null if absent.
// Needs a current context.
void* proc(const char* name);

// The framebuffer the application sees as 0 (the current surface's FBO).
uint32_t default_framebuffer();

}  // namespace aa::bridge::gl
