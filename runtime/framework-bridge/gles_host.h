#pragma once
// OpenGL ES as an application expects it, over the driver's desktop OpenGL (ADR-014): the one
// place where the two differ, for the Java bindings (framework_gles.cpp) and for native code
// (gles_native.cpp) alike.

#include <atomic>
#include <cstdint>

#include "framework-bridge/gl_host.h"

namespace aa::bridge::gl {

// The OpenGL ES function `name` with the host's calling convention: a wrapper where desktop
// OpenGL behaves otherwise or has no such function (framebuffer 0, version and extensions,
// shaders without #version, texture formats of ES extensions, the float and fixed-point functions
// of OpenGL ES 1.x), else the driver's own, also found under its name without the suffix of an ES
// extension (glGenVertexArraysOES). Null if there is none. Needs a current context.
void* es_proc(const char* name);

// The extensions announced (glGetString, glGetStringi): only what works through this layer.
const char* es_extensions();

// The driver's own function, looked up once: for what is below the wrappers of es_proc.
template <typename Fn>
class Driver {
 public:
  explicit Driver(const char* name) : name_(name) {}
  template <typename... A>
  auto operator()(A... args) {
    void* p = p_.load(std::memory_order_acquire);
    if (!p) p_.store(p = proc(name_), std::memory_order_release);
    return reinterpret_cast<Fn>(p)(args...);
  }

 private:
  const char* name_;
  std::atomic<void*> p_{nullptr};
};

// Images read from memory (unpacked) or written to it (packed) as plain rows without padding, from no buffer object:
// the application's own way is put back at the end.
class PlainRows {
 public:
  enum class Way { kUnpack, kPack };
  explicit PlainRows(Way way);
  ~PlainRows();
  PlainRows(const PlainRows&) = delete;
  PlainRows& operator=(const PlainRows&) = delete;

 private:
  bool pack_;
  int32_t buffer_ = 0, had_[4] = {};
};

// An OpenGL ES function, looked up once (the driver answers the same for all its contexts).
template <typename Fn>
class GlProc {
 public:
  constexpr explicit GlProc(const char* name) : name_(name) {}
  Fn get() {
    void* p = p_.load(std::memory_order_acquire);
    if (!p) {
      p = es_proc(name_);
      p_.store(p, std::memory_order_release);
    }
    return reinterpret_cast<Fn>(p);
  }
  explicit operator bool() { return get() != nullptr; }
  template <typename... A>
  auto operator()(A... args) {
    return get()(args...);
  }

 private:
  const char* name_;
  std::atomic<void*> p_{nullptr};
};

}  // namespace aa::bridge::gl
