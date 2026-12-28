#pragma once
// EGLImage of an AHardwareBuffer, and the textures made from one (EGL_ANDROID_image_native_buffer, GL_OES_EGL_image).
//
// On a phone, such a texture is the buffer. Here the buffer is ordinary memory (hardware_buffer.h) and the texture a
// copy of it, kept the same by copying at the points where OpenGL ES lets the two sides see each other's work:
//  - what the processor changed goes to the texture before the next command that may use it;
//  - what a command drew into the texture comes back when its context flushes (glFlush, glFinish, glFenceSync, glClientWaitSync,
//    an EGL fence, eglSwapBuffers, eglMakeCurrent), which a producer must do before it gives the buffer away.
// The second one waits for the graphics card. A texture nobody draws into costs one comparison per draw.

#include <cstdint>
#include <memory>

#include "framework-bridge/egl_core.h"

namespace aa::bridge {

// eglCreateImage(KHR) and eglDestroyImage(KHR), as the functions of egl_core.h. `client`: the EGLClientBuffer of an
// AHardwareBuffer, which is the buffer itself (eglGetNativeClientBufferANDROID).
int64_t core_create_image(int64_t context, int32_t target, const void* client, const egl::Attributes& attribs);
bool core_destroy_image(int64_t image);

namespace gl {

// The textures of a share group made from images; made with its first context, gone with its last (gl_host.cpp).
struct ImageTextures;
std::shared_ptr<ImageTextures> make_image_textures();

// glEGLImageTargetTexture2DOES, for the texture bound to `target`. GL_INVALID_VALUE for no image, GL_INVALID_OPERATION
// for one that `target` cannot show.
void image_target_texture(uint32_t target, int64_t image);

// For the wrappers of gles_host.cpp and egl_core.cpp. None does anything in a share group without such a texture, or
// without a current context.
void images_before_draw();     // a command that reads textures and writes to the draw framebuffer
void images_before_read();     // one that only reads
void images_flush();           // the commands so far are to be visible to the others
void images_target_changed();  // the draw framebuffer, or what it is made of
void images_bound(uint32_t texture);
void images_written();         // glTexSubImage2D and its like, into the texture bound to GL_TEXTURE_2D
void images_replaced();        // glTexImage2D and its like are about to give that texture an image of its own
void images_deleted(int32_t n, const uint32_t* textures);  // about to be

}  // namespace gl
}  // namespace aa::bridge
