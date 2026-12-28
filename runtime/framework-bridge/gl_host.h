#pragma once
// OpenGL ES over the driver's desktop OpenGL (ADR-014): the host side of EGL. A context is a WGL
// context of OpenGL 4.3 or later (compatibility profile, whose ARB_ES2/ES3_compatibility accept
// GLES shaders as they are) made on its own hidden window; a surface is a framebuffer object of
// that context with several colour buffers, whose images eglSwapBuffers has a thread read back for
// Android's compositor.

#include <cstdint>
#include <functional>
#include <memory>
#include <string>

namespace aa::bridge {
struct PixelBuffer;  // internal.h
}

namespace aa::bridge::gl {

// Whether this Windows has a hardware OpenGL driver of 4.3 or later (not GDI's 1.1), and why not.
bool available(std::string* why = nullptr);

struct Context;
struct Surface;
struct ImageTextures;  // egl_image.h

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
// The textures its share group made from images; null without one.
ImageTextures* image_textures();

// An image of a surface: top row first, in RGBA bytes (Skia's N32 in this build, as the
// compositor's buffers hold it), premultiplied as GL leaves it; and what reading it took. Called
// on the context's reader thread, without the runtime's lock.
using Deliver =
    std::function<void(std::shared_ptr<PixelBuffer> pixels, int32_t width, int32_t height, int64_t read_nanos)>;

// eglSwapBuffers of the current surface: its image goes to the context's reader, which waits for
// the driver, reads it and delivers it, the images of a surface in their order. The application
// goes on at once in another colour buffer, whose content is undefined, as Android's buffer queue
// gives one; with three buffers, it waits here while two images are on their way. False without a
// current context of the surface, or when the driver refuses the reader's context.
bool swap(Surface& s, Deliver deliver);
// Waits until every image given to the reader has been delivered. Without the runtime's lock:
// a delivery may take it.
void finish(Surface& s);

// A GL entry point of the driver (opengl32 for 1.1, wglGetProcAddress beyond); null if absent.
// Needs a current context.
void* proc(const char* name);

// The framebuffer the application sees as 0 (the current surface's FBO).
uint32_t default_framebuffer();

}  // namespace aa::bridge::gl
