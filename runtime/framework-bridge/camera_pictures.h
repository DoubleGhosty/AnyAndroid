#pragma once
// The pictures of the host's camera as Android's streams have them (framework_camera.cpp).
#include <cstdint>

#include "framework-bridge/internal.h"

namespace aa::bridge {

namespace camera {

// The part `crop` of a picture, and of it as much of the middle as has the shape of to_width x to_height, at that size
// (ANDROID_SCALER_CROP_REGION). The rectangle is brought back inside the picture.
void crop_picture(const uint32_t* in, int32_t width, int32_t height, CropRect crop, uint32_t* out, int32_t to_width,
                  int32_t to_height);
// Left for right.
void mirror_picture(uint32_t* pixels, int32_t width, int32_t height);

}  // namespace camera

// aa.host.HostCamera and aa.host.CameraPictures.
void register_framework_camera(rt::NativeRegistry& r);

}  // namespace aa::bridge
