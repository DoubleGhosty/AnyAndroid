// libm, the rest: long double (IEEE binary128 on Android x86_64 and arm64, computed by libquadmath),
// complex numbers, the floating-point environment, and BSD's older functions. As bionic's libm
// (FreeBSD's msun), none of them sets errno.

#include <math.h>
#include <quadmath.h>

#include <algorithm>
#include <cfloat>
#include <climits>
#include <cmath>
#include <cstdint>
#include <cstring>

#include "bionic/internal.h"

namespace aa::bionic {

namespace {

using quad = __float128;
__extension__ typedef __complex__ float cfloat;
__extension__ typedef __complex__ double cdouble;
using cquad = __complex128;

// --- long double ----------------------------------------------------------------------------------

template <quad (*F)(quad)>
quad AA_SYSV q1(quad v) {
  return F(v);
}
template <quad (*F)(quad, quad)>
quad AA_SYSV q2(quad a, quad b) {
  return F(a, b);
}
int64_t AA_SYSV bi_llroundl(quad v) { return llroundq(v); }
int64_t AA_SYSV bi_llrintl(quad v) { return llrintq(v); }
quad AA_SYSV bi_ldexpl(quad v, int e) { return ldexpq(v, e); }
quad AA_SYSV bi_frexpl(quad v, int* e) { return frexpq(v, e); }
quad AA_SYSV bi_modfl(quad v, quad* i) { return modfq(v, i); }
quad AA_SYSV bi_fmal(quad a, quad b, quad c) { return fmaq(a, b, c); }
quad AA_SYSV bi_nanl(const char*) { return nanq(""); }
void AA_SYSV bi_sincosl(quad v, quad* s, quad* c) { sincosq(v, s, c); }

// --- the types' common functions --------------------------------------------------------------------

template <typename T>
struct Real;
template <>
struct Real<float> {
  static constexpr int kDigits = 24;
  static float ldexp(float v, int e) { return ::ldexpf(v, e); }
  static float frexp(float v, int* e) { return ::frexpf(v, e); }
  static float lgamma(float v) { return ::lgammaf(v); }
  static float floor(float v) { return ::floorf(v); }
  static bool nan(float v) { return v != v; }
  static bool finite(float v) { return v - v == 0; }
  static bool negative(float v) { return std::signbit(v); }
};
template <>
struct Real<double> {
  static constexpr int kDigits = 53;
  static double ldexp(double v, int e) { return ::ldexp(v, e); }
  static double frexp(double v, int* e) { return ::frexp(v, e); }
  static double lgamma(double v) { return ::lgamma(v); }
  static double floor(double v) { return ::floor(v); }
  static bool nan(double v) { return v != v; }
  static bool finite(double v) { return v - v == 0; }
  static bool negative(double v) { return std::signbit(v); }
};
template <>
struct Real<quad> {
  static constexpr int kDigits = 113;
  static quad ldexp(quad v, int e) { return ldexpq(v, e); }
  static quad frexp(quad v, int* e) { return frexpq(v, e); }
  static quad lgamma(quad v) { return lgammaq(v); }
  static quad floor(quad v) { return floorq(v); }
  static bool nan(quad v) { return isnanq(v) != 0; }
  static bool finite(quad v) { return finiteq(v) != 0; }
  static bool negative(quad v) { return signbitq(v) != 0; }
};

// FP_ILOGB0 is -INT_MAX, FP_ILOGBNAN and an infinity INT_MAX.
template <typename T>
int AA_SYSV bi_ilogb(T v) {
  if (v == 0) return -INT_MAX;
  if (!Real<T>::finite(v)) return INT_MAX;
  int e;
  Real<T>::frexp(v, &e);
  return e - 1;
}
template <typename T>
T AA_SYSV bi_scalbln(T v, int64_t e) {
  return Real<T>::ldexp(v, int(std::clamp<int64_t>(e, -50000, 50000)));
}
template <typename T>
T AA_SYSV bi_significand(T v) {
  if (v == 0 || !Real<T>::finite(v)) return v;
  int e;
  return Real<T>::ldexp(Real<T>::frexp(v, &e), 1);
}
template <typename T>
int AA_SYSV bi_finite(T v) {
  return Real<T>::finite(v);
}
template <typename T>
int AA_SYSV bi_signbit(T v) {
  return Real<T>::negative(v);
}

// scalb(x, fn) as msun's e_scalb.c.
template <typename T>
T AA_SYSV bi_scalb(T x, T fn) {
  if (Real<T>::nan(x) || Real<T>::nan(fn)) return x * fn;
  if (!Real<T>::finite(fn)) return fn > 0 ? x * fn : x / -fn;
  if (Real<T>::floor(fn) != fn) return (fn - fn) / (fn - fn);
  return Real<T>::ldexp(x, fn > 65000 ? 65000 : fn < -65000 ? -65000 : int(fn));
}

// The remainder of the division rounded to nearest (ties to even), and the low 31 bits of its
// quotient with its sign, by long division as msun's s_remquo.c.
template <typename T>
T AA_SYSV bi_remquo(T x, T y, int* quotient) {
  using R = Real<T>;
  if (y == 0 || !R::finite(x) || R::nan(y)) return (x * y) / (x * y);
  const bool negative = R::negative(x) != R::negative(y);
  const T ay = y < 0 ? -y : y;
  T r = x < 0 ? -x : x;
  uint32_t q = 0;
  if (r != 0 && R::finite(y)) {
    int ex, ey;
    __extension__ using wide = unsigned __int128;
    wide mx = wide(R::ldexp(R::frexp(r, &ex), R::kDigits));
    const wide my = wide(R::ldexp(R::frexp(ay, &ey), R::kDigits));
    if (ex >= ey) {
      for (int i = ex - ey;; --i, mx <<= 1) {
        q <<= 1;
        if (mx >= my) mx -= my, q |= 1;
        if (i == 0) break;
      }
      r = R::ldexp(T(mx), ey - R::kDigits);
    }
    // r < |y|: round the quotient to nearest. r > |y| - r, without overflow or rounding (the
    // difference of two numbers within a factor of 2 is exact; else the comparison is clear).
    const T rest = ay - r;
    if (r > rest || (r == rest && (q & 1))) r = -rest, ++q;
  }
  q &= 0x7fffffff;
  *quotient = negative ? -int(q) : int(q);
  return R::negative(x) ? -r : r;
}

// nexttoward: the direction is a long double whatever the first argument.
template <typename T>
T step_towards(T x, quad y) {
  if (x != x || isnanq(y)) return x + T(y);
  if (quad(x) == y) return T(y);
  const T target = quad(x) < y ? std::numeric_limits<T>::infinity() : -std::numeric_limits<T>::infinity();
  return std::nextafter(x, target);
}
double AA_SYSV bi_nexttoward(double x, quad y) { return step_towards(x, y); }
float AA_SYSV bi_nexttowardf(float x, quad y) { return step_towards(x, y); }

// --- the gamma function's logarithm ------------------------------------------------------------------

int g_signgam = 0;  // the variable `signgam`

// Its sign: Gamma is negative between -1 and 0, -3 and -2...; msun gives -1 for -0.
template <typename T>
int gamma_sign(T v) {
  if (v == 0) return Real<T>::negative(v) ? -1 : 1;
  if (v > 0 || !Real<T>::finite(v)) return 1;
  const T below = Real<T>::floor(v);
  if (below == v) return 1;  // a pole
  return Real<T>::floor(below / 2) * 2 == below ? 1 : -1;
}
template <typename T>
T AA_SYSV bi_lgamma_r(T v, int* sign) {
  *sign = gamma_sign(v);
  return Real<T>::lgamma(v);
}
template <typename T>
T AA_SYSV bi_lgamma(T v) {
  return bi_lgamma_r(v, &g_signgam);
}

// --- Bessel functions ----------------------------------------------------------------------------------

double AA_SYSV bi_j0(double v) { return ::_j0(v); }
double AA_SYSV bi_j1(double v) { return ::_j1(v); }
double AA_SYSV bi_jn(int n, double v) { return ::_jn(n, v); }
// The second kind: -infinity at 0, not a number below; order -n is (-1)^n times order n.
double AA_SYSV bi_yn(int n, double v) {
  if (v != v || v < 0) return v < 0 ? std::numeric_limits<double>::quiet_NaN() : v + v;
  const bool odd = n < 0 && (n & 1);
  const double r = v == 0 ? -std::numeric_limits<double>::infinity() : ::_yn(n < 0 ? -n : n, v);
  return odd ? -r : r;
}
double AA_SYSV bi_y0(double v) { return bi_yn(0, v); }
double AA_SYSV bi_y1(double v) { return bi_yn(1, v); }
float AA_SYSV bi_j0f(float v) { return float(::_j0(v)); }
float AA_SYSV bi_j1f(float v) { return float(::_j1(v)); }
float AA_SYSV bi_jnf(int n, float v) { return float(::_jn(n, v)); }
float AA_SYSV bi_y0f(float v) { return float(bi_yn(0, v)); }
float AA_SYSV bi_y1f(float v) { return float(bi_yn(1, v)); }
float AA_SYSV bi_ynf(int n, float v) { return float(bi_yn(n, v)); }

// --- complex numbers --------------------------------------------------------------------------------------
// System V: a float _Complex in one xmm register, a double _Complex in two, a long double _Complex
// in memory. AArch64 keeps each part in a register of its own (guest_abi.cpp).

#define AA_COMPLEX_FUNCTIONS(X) \
  X(cacos) X(cacosh) X(casin) X(casinh) X(catan) X(catanh) X(ccos) X(ccosh) X(cexp) X(clog) X(csin) X(csinh) X(csqrt) X(ctan) X(ctanh)
#define X(name)                                                     \
  cdouble AA_SYSV bi_##name(cdouble z) { return __builtin_##name(z); } \
  cfloat AA_SYSV bi_##name##f(cfloat z) { return __builtin_##name##f(z); } \
  cquad AA_SYSV bi_##name##l(cquad z) { return name##q(z); }
AA_COMPLEX_FUNCTIONS(X)
#undef X
cdouble AA_SYSV bi_cpow(cdouble a, cdouble b) { return __builtin_cpow(a, b); }
cfloat AA_SYSV bi_cpowf(cfloat a, cfloat b) { return __builtin_cpowf(a, b); }
cquad AA_SYSV bi_cpowl(cquad a, cquad b) { return cpowq(a, b); }
cdouble AA_SYSV bi_cproj(cdouble z) { return __builtin_cproj(z); }
cfloat AA_SYSV bi_cprojf(cfloat z) { return __builtin_cprojf(z); }
cquad AA_SYSV bi_cprojl(cquad z) { return cprojq(z); }
cdouble AA_SYSV bi_conj(cdouble z) { return ~z; }
cfloat AA_SYSV bi_conjf(cfloat z) { return ~z; }
cquad AA_SYSV bi_conjl(cquad z) { return ~z; }
double AA_SYSV bi_cabs(cdouble z) { return ::hypot(__real__ z, __imag__ z); }
float AA_SYSV bi_cabsf(cfloat z) { return ::hypotf(__real__ z, __imag__ z); }
quad AA_SYSV bi_cabsl(cquad z) { return hypotq(__real__ z, __imag__ z); }
double AA_SYSV bi_carg(cdouble z) { return ::atan2(__imag__ z, __real__ z); }
float AA_SYSV bi_cargf(cfloat z) { return ::atan2f(__imag__ z, __real__ z); }
quad AA_SYSV bi_cargl(cquad z) { return atan2q(__imag__ z, __real__ z); }
double AA_SYSV bi_creal(cdouble z) { return __real__ z; }
float AA_SYSV bi_crealf(cfloat z) { return __real__ z; }
quad AA_SYSV bi_creall(cquad z) { return __real__ z; }
double AA_SYSV bi_cimag(cdouble z) { return __imag__ z; }
float AA_SYSV bi_cimagf(cfloat z) { return __imag__ z; }
quad AA_SYSV bi_cimagl(cquad z) { return __imag__ z; }

// --- the floating-point environment --------------------------------------------------------------------------
// bionic's libm/fenv-x86_64.cpp: the x87 unit's and SSE's, together. AArch64 code has its own
// functions (runtime/arm64/guest_abi.cpp).

struct Fenv {  // fenv_t (bits/fenv_x86_64.h)
  struct {
    uint32_t control, status, tag, others[4];
  } x87;
  uint32_t mxcsr;
};
static_assert(sizeof(Fenv) == 32);
const Fenv kDefaultFenv = {{0xffff037f, 0xffff0000, 0xffffffff, {0, 0, 0, 0xffff0000}}, 0x1f80};
constexpr uint32_t kAllExceptions = 0x3f;
constexpr int kMxcsrMaskShift = 7;

uint32_t mxcsr() {
  uint32_t v;
  __asm__ volatile("stmxcsr %0" : "=m"(v));
  return v;
}
void set_mxcsr(uint32_t v) { __asm__ volatile("ldmxcsr %0" : : "m"(v)); }
uint16_t x87_control() {
  uint16_t v;
  __asm__ volatile("fnstcw %0" : "=m"(v));
  return v;
}
void set_x87_control(uint16_t v) { __asm__ volatile("fldcw %0" : : "m"(v)); }
uint16_t x87_status() {
  uint16_t v;
  __asm__ volatile("fnstsw %0" : "=am"(v));
  return v;
}
// The exceptions of `mask` set to those of `flags` in both units.
void set_exceptions(uint32_t mask, uint32_t flags) {
  Fenv env;
  __asm__ volatile("fnstenv %0" : "=m"(env.x87));
  env.x87.status = (env.x87.status & ~mask) | (flags & mask);
  __asm__ volatile("fldenv %0" : : "m"(env.x87));
  set_mxcsr((mxcsr() & ~mask) | (flags & mask));
}

int AA_SYSV bi_feclearexcept(int excepts) {
  set_exceptions(uint32_t(excepts) & kAllExceptions, 0);
  return 0;
}
int AA_SYSV bi_fetestexcept(int excepts) { return int((x87_status() | mxcsr()) & uint32_t(excepts) & kAllExceptions); }
int AA_SYSV bi_fegetexceptflag(uint32_t* flags, int excepts) {
  *flags = uint32_t(bi_fetestexcept(excepts));
  return 0;
}
int AA_SYSV bi_fesetexceptflag(const uint32_t* flags, int excepts) {
  set_exceptions(uint32_t(excepts) & kAllExceptions, *flags);
  return 0;
}
int AA_SYSV bi_feraiseexcept(int excepts) {
  const uint32_t e = uint32_t(excepts) & kAllExceptions;
  set_exceptions(e, e);
  __asm__ volatile("fwait");
  return 0;
}
int AA_SYSV bi_fegetenv(Fenv* env) {
  __asm__ volatile("fnstenv %0" : "=m"(env->x87));
  env->mxcsr = mxcsr();
  set_x87_control(uint16_t(env->x87.control));  // fnstenv masks every exception
  return 0;
}
int AA_SYSV bi_fesetenv(const Fenv* env) {
  __asm__ volatile("fldenv %0" : : "m"(env->x87));
  set_mxcsr(env->mxcsr);
  return 0;
}
int AA_SYSV bi_feholdexcept(Fenv* env) {
  __asm__ volatile("fnstenv %0" : "=m"(env->x87));
  __asm__ volatile("fnclex");
  env->mxcsr = mxcsr();
  set_mxcsr((env->mxcsr & ~kAllExceptions) | (kAllExceptions << kMxcsrMaskShift));
  return 0;
}
int AA_SYSV bi_feupdateenv(const Fenv* env) {
  const int raised = bi_fetestexcept(int(kAllExceptions));
  bi_fesetenv(env);
  return bi_feraiseexcept(raised);
}
// The exceptions that trap before the call, those of `mask` trapping or not after it.
int set_traps(uint32_t mask, bool trap) {
  mask &= kAllExceptions;
  const uint16_t control = x87_control();
  const uint32_t sse = mxcsr();
  if (mask) {
    set_x87_control(uint16_t(trap ? control & ~mask : control | mask));
    set_mxcsr(trap ? sse & ~(mask << kMxcsrMaskShift) : sse | (mask << kMxcsrMaskShift));
  }
  return int(~(control | (sse >> kMxcsrMaskShift)) & kAllExceptions);
}
int AA_SYSV bi_feenableexcept(int mask) { return set_traps(uint32_t(mask), true); }
int AA_SYSV bi_fedisableexcept(int mask) { return set_traps(uint32_t(mask), false); }
int AA_SYSV bi_fegetexcept() { return int(~uint32_t(x87_control()) & kAllExceptions); }

// --- fpclassify.cpp: the functions behind math.h's macros in old headers ------------------------------

template <typename T>
constexpr T least_normal() {
  T v = 1;
  for (int i = sizeof(T) == 4 ? 126 : sizeof(T) == 8 ? 1022 : 16382; i; --i) v /= 2;
  return v;
}
template <typename T>
int AA_SYSV bi_fpclassify(T v) {
  constexpr T least = least_normal<T>();
  if (v != v) return 2;       // FP_NAN
  if (v - v != 0) return 1;   // FP_INFINITE
  if (v == 0) return 16;      // FP_ZERO
  return (v < 0 ? -v : v) < least ? 8 : 4;  // FP_SUBNORMAL, FP_NORMAL
}
template <typename T, int Class>
int AA_SYSV bi_is_class(T v) {
  return bi_fpclassify<T>(v) == Class;
}
template <typename T>
int AA_SYSV bi_isfinite(T v) {
  return v - v == 0;
}
template <typename T>
void add_classification(Table& t, const char* const (&names)[8]) {
  void* functions[] = {addr(&bi_isfinite<T>), addr(&bi_is_class<T, 1>), addr(&bi_is_class<T, 2>), addr(&bi_is_class<T, 4>)};
  for (size_t i = 0; i < 8; ++i) t[names[i]] = functions[i / 2];
}

}  // namespace

void add_math_long(Table& t) {
  t["__fpclassify"] = t["__fpclassifyd"] = addr(&bi_fpclassify<double>);
  t["__fpclassifyf"] = addr(&bi_fpclassify<float>);
  t["__fpclassifyl"] = addr(&bi_fpclassify<quad>);
  add_classification<double>(t, {"isfinite", "__isfinite", "isinf", "__isinf", "isnan", "__isnan", "isnormal", "__isnormal"});
  add_classification<float>(t, {"isfinitef", "__isfinitef", "isinff", "__isinff", "isnanf", "__isnanf", "isnormalf", "__isnormalf"});
  add_classification<quad>(t, {"isfinitel", "__isfinitel", "isinfl", "__isinfl", "isnanl", "__isnanl", "isnormall", "__isnormall"});
#define Q1(name) t[#name "l"] = addr(&q1<&name##q>)
#define Q2(name) t[#name "l"] = addr(&q2<&name##q>)
  Q1(sin), Q1(cos), Q1(tan), Q1(asin), Q1(acos), Q1(atan), Q1(sinh), Q1(cosh), Q1(tanh), Q1(asinh), Q1(acosh), Q1(atanh);
  Q1(exp), Q1(exp2), Q1(expm1), Q1(log), Q1(log2), Q1(log10), Q1(log1p), Q1(logb), Q1(sqrt), Q1(cbrt), Q1(tgamma);
  Q1(fabs), Q1(floor), Q1(ceil), Q1(round), Q1(trunc), Q1(rint), Q1(nearbyint), Q1(erf), Q1(erfc);
  Q2(atan2), Q2(pow), Q2(hypot), Q2(fmod), Q2(remainder), Q2(copysign), Q2(fmin), Q2(fmax), Q2(fdim), Q2(nextafter);
#undef Q1
#undef Q2
  t["nexttowardl"] = t["nextafterl"];
  t["nexttoward"] = addr(&bi_nexttoward);
  t["nexttowardf"] = addr(&bi_nexttowardf);
  t["lroundl"] = t["llroundl"] = addr(&bi_llroundl);
  t["lrintl"] = t["llrintl"] = addr(&bi_llrintl);
  t["ldexpl"] = t["scalbnl"] = addr(&bi_ldexpl);
  t["frexpl"] = addr(&bi_frexpl);
  t["modfl"] = addr(&bi_modfl);
  t["fmal"] = addr(&bi_fmal);
  t["nanl"] = addr(&bi_nanl);
  t["sincosl"] = addr(&bi_sincosl);

  t["ilogb"] = addr(&bi_ilogb<double>);
  t["ilogbf"] = addr(&bi_ilogb<float>);
  t["ilogbl"] = addr(&bi_ilogb<quad>);
  t["scalbln"] = addr(&bi_scalbln<double>);
  t["scalblnf"] = addr(&bi_scalbln<float>);
  t["scalblnl"] = addr(&bi_scalbln<quad>);
  t["significand"] = addr(&bi_significand<double>);
  t["significandf"] = addr(&bi_significand<float>);
  t["significandl"] = addr(&bi_significand<quad>);
  t["finite"] = addr(&bi_finite<double>);
  t["finitef"] = addr(&bi_finite<float>);
  t["__signbit"] = addr(&bi_signbit<double>);
  t["__signbitf"] = addr(&bi_signbit<float>);
  t["__signbitl"] = addr(&bi_signbit<quad>);
  t["scalb"] = addr(&bi_scalb<double>);
  t["scalbf"] = addr(&bi_scalb<float>);
  t["remquo"] = addr(&bi_remquo<double>);
  t["remquof"] = addr(&bi_remquo<float>);
  t["remquol"] = addr(&bi_remquo<quad>);
  t["drem"] = t["remainder"];
  t["dremf"] = t["remainderf"];

  // gamma and gamma_r are the logarithm too, as in 4.2BSD.
  t["signgam"] = &g_signgam;
  t["lgamma"] = t["gamma"] = addr(&bi_lgamma<double>);
  t["lgammaf"] = t["gammaf"] = addr(&bi_lgamma<float>);
  t["lgammal"] = addr(&bi_lgamma<quad>);
  t["lgamma_r"] = t["gamma_r"] = addr(&bi_lgamma_r<double>);
  t["lgammaf_r"] = t["gammaf_r"] = addr(&bi_lgamma_r<float>);
  t["lgammal_r"] = addr(&bi_lgamma_r<quad>);

  t["j0"] = addr(&bi_j0), t["j1"] = addr(&bi_j1), t["jn"] = addr(&bi_jn);
  t["y0"] = addr(&bi_y0), t["y1"] = addr(&bi_y1), t["yn"] = addr(&bi_yn);
  t["j0f"] = addr(&bi_j0f), t["j1f"] = addr(&bi_j1f), t["jnf"] = addr(&bi_jnf);
  t["y0f"] = addr(&bi_y0f), t["y1f"] = addr(&bi_y1f), t["ynf"] = addr(&bi_ynf);

#define X(name) t[#name] = addr(&bi_##name), t[#name "f"] = addr(&bi_##name##f), t[#name "l"] = addr(&bi_##name##l);
  AA_COMPLEX_FUNCTIONS(X)
  X(cpow) X(cproj) X(conj) X(cabs) X(carg) X(creal) X(cimag)
#undef X

  t["__fe_dfl_env"] = const_cast<Fenv*>(&kDefaultFenv);
  t["feclearexcept"] = addr(&bi_feclearexcept);
  t["fetestexcept"] = addr(&bi_fetestexcept);
  t["fegetexceptflag"] = addr(&bi_fegetexceptflag);
  t["fesetexceptflag"] = addr(&bi_fesetexceptflag);
  t["feraiseexcept"] = addr(&bi_feraiseexcept);
  t["fegetenv"] = addr(&bi_fegetenv);
  t["fesetenv"] = addr(&bi_fesetenv);
  t["feholdexcept"] = addr(&bi_feholdexcept);
  t["feupdateenv"] = addr(&bi_feupdateenv);
  t["feenableexcept"] = addr(&bi_feenableexcept);
  t["fedisableexcept"] = addr(&bi_fedisableexcept);
  t["fegetexcept"] = addr(&bi_fegetexcept);
}

}  // namespace aa::bionic
