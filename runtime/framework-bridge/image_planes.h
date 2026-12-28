#pragma once
// What ImageReader and ImageWriter share (android_media_Utils.cpp and the Image natives of both files,
// android-17.0.0_r1): the fields their images keep native state in, and the planes of a locked buffer.
#include <cstdint>
#include <memory>

#include "framework-bridge/hardware_buffer.h"
#include "framework-bridge/internal.h"

namespace aa::bridge {

int64_t image_long(rt::Runtime& rt, rt::Handle object, const char* name);
void set_image_long(rt::Runtime& rt, rt::Handle object, const char* name, int64_t value);
void set_image_int(rt::Runtime& rt, rt::Handle object, const char* name, int32_t value);
void set_image_object(rt::Runtime& rt, rt::Handle object, const char* name, const char* type, rt::Handle value);

// Throws `cls`, its message printed with `value`.
[[noreturn]] void image_error(rt::Runtime& rt, const char* cls, const char* format, uint32_t value);

// A buffer locked for the processor since its planes were asked for.
struct ImageLock {
  bool locked = false, written = false;
  void lock(HardwareBuffer& b, bool for_writing);
  void unlock(HardwareBuffer& b);  // harmless when it is not locked
};

// Image_createSurfacePlanes: an array of `count` SurfacePlane (its class, and that of the image it belongs to) over
// `b`, read as `format`. A PRIVATE image has none, and is not locked.
rt::Handle create_image_planes(rt::Runtime& rt, rt::Handle image, const char* image_class, int32_t count, uint32_t format,
                               const std::shared_ptr<HardwareBuffer>& b, ImageLock& lock, bool for_writing);

}  // namespace aa::bridge
