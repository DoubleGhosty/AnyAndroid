// android_dataspace values (nativewindow's data_space.h) and Skia's colour spaces, as
// frameworks/base/libs/hwui/utils/Color.cpp converts them at android-17.0.0_r1.
#pragma once

#include <cstdint>

#include "include/core/SkColorSpace.h"
#include "include/core/SkColorType.h"
#include "include/core/SkRefCnt.h"

namespace aa::bridge {

constexpr int32_t kDataSpaceUnknown = 0;  // ADATASPACE_UNKNOWN

// ColorSpaceToADataSpace: kDataSpaceUnknown for null and for a space without a constant.
int32_t data_space_of(const SkColorSpace* space, SkColorType type);
// DataSpaceToColorSpace: sRGB for kDataSpaceUnknown, null for one Skia has no equivalent of.
sk_sp<SkColorSpace> color_space_of(int32_t data_space);

}  // namespace aa::bridge
