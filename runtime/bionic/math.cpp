// libm: the host's math functions (same double and float results for the usual functions; both
// follow IEEE 754), behind System V entry points. lround and lrint return a 64-bit long.
// long double functions (binary128 on Android x86_64) are not provided.

#include <math.h>

#include <cmath>
#include <cstdint>

#include "bionic/internal.h"

namespace aa::bionic {

namespace {

using D1 = double (*)(double);
using D2 = double (*)(double, double);
using F1 = float (*)(float);
using F2 = float (*)(float, float);

#define D(fn) t[#fn] = WRAP(static_cast<D1>(&::fn))
#define DD(fn) t[#fn] = WRAP(static_cast<D2>(&::fn))
#define F(fn) t[#fn] = WRAP(static_cast<F1>(&::fn))
#define FF(fn) t[#fn] = WRAP(static_cast<F2>(&::fn))

int64_t AA_SYSV bi_lround(double v) { return int64_t(::llround(v)); }
int64_t AA_SYSV bi_lroundf(float v) { return int64_t(::llroundf(v)); }
int64_t AA_SYSV bi_lrint(double v) { return int64_t(::llrint(v)); }
int64_t AA_SYSV bi_lrintf(float v) { return int64_t(::llrintf(v)); }
// The rounding mode (fenv.h), in the control words of the x87 and SSE units: bits/fenv_x86_64.h's
// values are the x87's own. AArch64 code has its own functions (runtime/arm64/guest_abi.cpp).
constexpr int kRoundingMask = 0xc00;
int AA_SYSV bi_fegetround() {
  uint16_t control;
  __asm__ volatile("fnstcw %0" : "=m"(control));
  return control & kRoundingMask;
}
int AA_SYSV bi_fesetround(int mode) {
  if (mode & ~kRoundingMask) return -1;
  uint16_t control;
  uint32_t mxcsr;
  __asm__ volatile("fnstcw %0" : "=m"(control));
  control = uint16_t((control & ~kRoundingMask) | mode);
  __asm__ volatile("fldcw %0" : : "m"(control));
  __asm__ volatile("stmxcsr %0" : "=m"(mxcsr));
  mxcsr = (mxcsr & ~(uint32_t(kRoundingMask) << 3)) | (uint32_t(mode) << 3);
  __asm__ volatile("ldmxcsr %0" : : "m"(mxcsr));
  return 0;
}
double AA_SYSV bi_ldexp(double v, int e) { return ::ldexp(v, e); }
float AA_SYSV bi_ldexpf(float v, int e) { return ::ldexpf(v, e); }
double AA_SYSV bi_frexp(double v, int* e) { return ::frexp(v, e); }
float AA_SYSV bi_frexpf(float v, int* e) { return ::frexpf(v, e); }
double AA_SYSV bi_modf(double v, double* i) { return ::modf(v, i); }
float AA_SYSV bi_modff(float v, float* i) { return ::modff(v, i); }
double AA_SYSV bi_fma(double a, double b, double c) { return ::fma(a, b, c); }
float AA_SYSV bi_fmaf(float a, float b, float c) { return ::fmaf(a, b, c); }
int AA_SYSV bi_ilogb(double v) { return ::ilogb(v); }
// nan/nanf: a quiet NaN (bionic's ignores the tag's payload the same way: 0x7ff8000000000000).
double AA_SYSV bi_nan(const char*) { return ::nan(""); }
float AA_SYSV bi_nanf(const char*) { return ::nanf(""); }
void AA_SYSV bi_sincos(double v, double* s, double* c) {
  *s = ::sin(v);
  *c = ::cos(v);
}
void AA_SYSV bi_sincosf(float v, float* s, float* c) {
  *s = ::sinf(v);
  *c = ::cosf(v);
}

}  // namespace

void add_math(Table& t) {
  t["nan"] = addr(&bi_nan);
  t["nanf"] = addr(&bi_nanf);
  D(sin), D(cos), D(tan), D(asin), D(acos), D(atan), D(sinh), D(cosh), D(tanh), D(asinh), D(acosh), D(atanh);
  D(exp), D(exp2), D(expm1), D(log), D(log2), D(log10), D(log1p), D(logb), D(sqrt), D(cbrt);
  D(fabs), D(floor), D(ceil), D(round), D(trunc), D(rint), D(nearbyint), D(erf), D(erfc), D(tgamma), D(lgamma);
  DD(atan2), DD(pow), DD(hypot), DD(fmod), DD(remainder), DD(copysign), DD(fmin), DD(fmax), DD(fdim), DD(nextafter);
  F(sinf), F(cosf), F(tanf), F(asinf), F(acosf), F(atanf), F(sinhf), F(coshf), F(tanhf), F(asinhf), F(acoshf), F(atanhf);
  F(expf), F(exp2f), F(expm1f), F(logf), F(log2f), F(log10f), F(log1pf), F(logbf), F(sqrtf), F(cbrtf);
  F(fabsf), F(floorf), F(ceilf), F(roundf), F(truncf), F(rintf), F(nearbyintf), F(erff), F(erfcf), F(tgammaf), F(lgammaf);
  FF(atan2f), FF(powf), FF(hypotf), FF(fmodf), FF(remainderf), FF(copysignf), FF(fminf), FF(fmaxf), FF(fdimf), FF(nextafterf);
  t["lround"] = addr(&bi_lround);
  t["lroundf"] = addr(&bi_lroundf);
  t["llround"] = addr(&bi_lround);
  t["llroundf"] = addr(&bi_lroundf);
  t["lrint"] = addr(&bi_lrint);
  t["lrintf"] = addr(&bi_lrintf);
  t["llrint"] = addr(&bi_lrint);
  t["llrintf"] = addr(&bi_lrintf);
  t["fegetround"] = addr(&bi_fegetround);
  t["fesetround"] = addr(&bi_fesetround);
  t["ldexp"] = addr(&bi_ldexp);
  t["ldexpf"] = addr(&bi_ldexpf);
  t["scalbn"] = addr(&bi_ldexp);
  t["scalbnf"] = addr(&bi_ldexpf);
  t["frexp"] = addr(&bi_frexp);
  t["frexpf"] = addr(&bi_frexpf);
  t["modf"] = addr(&bi_modf);
  t["modff"] = addr(&bi_modff);
  t["fma"] = addr(&bi_fma);
  t["fmaf"] = addr(&bi_fmaf);
  t["ilogb"] = addr(&bi_ilogb);
  t["sincos"] = addr(&bi_sincos);
  t["sincosf"] = addr(&bi_sincosf);
}

}  // namespace aa::bionic
