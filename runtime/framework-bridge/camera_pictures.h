#pragma once
// The pictures of the host's camera as Android's streams have them (framework_camera.cpp).
#include <cstddef>
#include <cstdint>

#include "framework-bridge/internal.h"

namespace aa::bridge {

namespace camera {

// The part `crop` of a picture, and of it as much of the middle as has the shape of to_width x to_height, at that size
// (ANDROID_SCALER_CROP_REGION). The rectangle is brought back inside the picture.
void crop_picture(const uint32_t* in, int32_t width, int32_t height, CropRect crop, uint32_t* out, int32_t to_width,
                  int32_t to_height);
// A picture (even sizes) as android.graphics.ImageFormat has NV21 (no padding) or YV12 (rows of 16), of the colours of a JPEG.
// How many bytes it takes; none is written when `room` is less.
size_t preview_frame(const uint32_t* rgba, int32_t width, int32_t height, bool yv12, uint8_t* out, size_t room);
// Left for right.
void mirror_picture(uint32_t* pixels, int32_t width, int32_t height);

}  // namespace camera

// aa.host.HostCamera and aa.host.CameraPictures.
void register_framework_camera(rt::NativeRegistry& r);
// android.hardware.Camera.
void register_framework_legacy_camera(rt::NativeRegistry& r);
// aa.host.NativeCamera, under libcamera2ndk (camera2ndk_native.cpp).
void register_framework_native_camera(rt::NativeRegistry& r);

}  // namespace aa::bridge
