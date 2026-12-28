// See data_space.h.
#include "framework-bridge/data_space.h"

#include <cmath>
#include <cstdint>

#include "modules/skcms/skcms.h"

namespace aa::bridge {

namespace {

// data_space.h's masks and values, and the ADATASPACE_* made of them.
constexpr int32_t kStandardMask = 63 << 16, kTransferMask = 31 << 22;
constexpr int32_t kBt709 = 1 << 16, kBt2020 = 6 << 16, kBt2020Constant = 7 << 16, kDciP3 = 10 << 16, kAdobeRgb = 11 << 16;
constexpr int32_t kLinear = 1 << 22, kSrgb = 2 << 22, kSmpte170m = 3 << 22, kGamma22 = 4 << 22, kGamma26 = 5 << 22,
                  kGamma28 = 6 << 22, kSt2084 = 7 << 22, kHlg = 8 << 22;
constexpr int32_t kSpaceScrgbLinear = 406913024, kSpaceSrgb = 142671872, kSpaceScrgb = 411107328,
                  kSpaceDisplayP3 = 143261696, kSpaceBt2020Pq = 163971072, kSpaceAdobeRgb = 151715840,
                  kSpaceBt2020 = 147193856, kSpaceBt709 = 281083904, kSpaceDciP3 = 155844608,
                  kSpaceSrgbLinear = 138477568, kSpaceBt2020Hlg = 168165376, kSpaceDisplayBt2020 = 142999552;

constexpr skcms_TransferFunction kTwoDotSix = {2.6f, 1.0f, 0.0f, 0.0f, 0.0f, 0.0f, 0.0f};
// ColorSpace.Named.DCI_P3's white point, which SkNamedGamut::kDisplayP3 has not.
constexpr skcms_Matrix3x3 kDciP3Gamut = {{
    {0.486143f, 0.323835f, 0.154234f},
    {0.226676f, 0.710327f, 0.0629966f},
    {0.000800549f, 0.0432385f, 0.78275f},
}};

bool near(float a, float b) { return std::fabs(a - b) < .002f; }
bool near(const skcms_TransferFunction& x, const skcms_TransferFunction& y) {
  return near(x.g, y.g) && near(x.a, y.a) && near(x.b, y.b) && near(x.c, y.c) && near(x.d, y.d) && near(x.e, y.e) &&
         near(x.f, y.f);
}
bool near(const skcms_Matrix3x3& x, const skcms_Matrix3x3& y) {
  for (int i = 0; i < 3; ++i) {
    for (int j = 0; j < 3; ++j) {
      if (!near(x.vals[i][j], y.vals[i][j])) return false;
    }
  }
  return true;
}

}  // namespace

int32_t data_space_of(const SkColorSpace* space, SkColorType type) {
  if (!space) return kDataSpaceUnknown;
  const bool f16 = type == kRGBA_F16_SkColorType;
  if (space->isSRGB()) return f16 ? kSpaceScrgb : kSpaceSrgb;
  skcms_TransferFunction fn;
  if (!space->isNumericalTransferFn(&fn)) {
    switch (skcms_TransferFunction_getType(&fn)) {
      case skcms_TFType_PQish: return kSpaceBt2020Pq;
      case skcms_TFType_HLGish: return kSpaceBt2020Hlg;
      default: return kDataSpaceUnknown;  // Android aborts
    }
  }
  skcms_Matrix3x3 gamut;
  if (!space->toXYZD50(&gamut)) return kDataSpaceUnknown;
  if (near(gamut, SkNamedGamut::kSRGB)) {
    if (near(fn, SkNamedTransferFn::kLinear)) return f16 ? kSpaceScrgbLinear : kSpaceSrgbLinear;
    if (near(fn, SkNamedTransferFn::kRec2020)) return kSpaceBt709;
  }
  if (near(fn, SkNamedTransferFn::kSRGB) && near(gamut, SkNamedGamut::kDisplayP3)) return kSpaceDisplayP3;
  if (near(fn, SkNamedTransferFn::k2Dot2) && near(gamut, SkNamedGamut::kAdobeRGB)) return kSpaceAdobeRgb;
  if (near(gamut, SkNamedGamut::kRec2020)) {
    if (near(fn, SkNamedTransferFn::kRec2020)) return kSpaceBt2020;
    if (near(fn, SkNamedTransferFn::kSRGB)) return kSpaceDisplayBt2020;
  }
  if (near(fn, kTwoDotSix) && near(gamut, kDciP3Gamut)) return kSpaceDciP3;
  return kDataSpaceUnknown;
}

sk_sp<SkColorSpace> color_space_of(int32_t data_space) {
  if (data_space == kDataSpaceUnknown) return SkColorSpace::MakeSRGB();
  if (data_space == kSpaceDciP3) return SkColorSpace::MakeRGB(kTwoDotSix, kDciP3Gamut);
  skcms_Matrix3x3 gamut;
  switch (data_space & kStandardMask) {
    case kBt709: gamut = SkNamedGamut::kSRGB; break;
    case kBt2020:
    case kBt2020Constant: gamut = SkNamedGamut::kRec2020; break;
    case kDciP3: gamut = SkNamedGamut::kDisplayP3; break;
    case kAdobeRgb: gamut = SkNamedGamut::kAdobeRGB; break;
    default: return nullptr;
  }
  auto power = [](float g) { return skcms_TransferFunction{g, 1.0f, 0.0f, 0.0f, 0.0f, 0.0f, 0.0f}; };
  switch (data_space & kTransferMask) {
    case kLinear: return SkColorSpace::MakeRGB(SkNamedTransferFn::kLinear, gamut);
    case kSrgb: return SkColorSpace::MakeRGB(SkNamedTransferFn::kSRGB, gamut);
    case kSmpte170m: return SkColorSpace::MakeRGB(SkNamedTransferFn::kRec2020, gamut);
    case kGamma22: return SkColorSpace::MakeRGB(power(2.2f), gamut);
    case kGamma26: return SkColorSpace::MakeRGB(kTwoDotSix, gamut);
    case kGamma28: return SkColorSpace::MakeRGB(power(2.8f), gamut);
    case kSt2084:
      return SkColorSpace::MakeRGB({-2.0f, -1.555223f, 1.860454f, 32 / 2523.0f, 2413 / 128.0f, -2392 / 128.0f, 8192 / 1305.0f},
                                   gamut);
    case kHlg: {
      skcms_TransferFunction fn;  // GetHLGScaleTransferFunction
      if (!skcms_TransferFunction_makeScaledHLGish(&fn, 0.314509843f, 2.f, 2.f, 1.f / 0.17883277f, 0.28466892f, 0.55991073f)) {
        return nullptr;
      }
      return SkColorSpace::MakeRGB(fn, gamut);
    }
    default: return nullptr;
  }
}

}  // namespace aa::bridge
