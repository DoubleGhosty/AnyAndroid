// libm beyond the usual functions (test_bionic.cpp, test_arm64.cpp): long double (binary128),
// complex numbers, fenv.h and BSD's older functions, called as a library of the NDK calls them, on
// x86_64 and on arm64. Declarations are bionic's (android-17.0.0_r1). Each function returns 0, or
// the line of the first check that failed. No arithmetic on long double here: it would need
// compiler-rt; the results are compared bit for bit, or within a few units in the last place.
#include <stdint.h>

#define CHECK(c) do { if (!(c)) return __LINE__; } while (0)
typedef long double quad;
_Static_assert(sizeof(quad) == 16, "binary128");

// Not inlined: clang would compare the numbers themselves, with a function of compiler-rt.
__attribute__((noinline)) static __int128 bits(quad v) {
  union { quad q; __int128 i; } u = {.q = v};
  return u.i;
}
// The same number, but for the last `ulps` units.
static int near(quad a, quad b, int ulps) {
  __int128 d = bits(a) - bits(b);
  return d <= ulps && d >= -ulps;
}
static int neard(double a, double b) {
  double d = a - b;
  return d < 1e-14 && d > -1e-14;
}
static int nearf(float a, float b) {
  float d = a - b;
  return d < 1e-6f && d > -1e-6f;
}

extern quad sinl(quad), cosl(quad), expl(quad), logl(quad), atanl(quad), atan2l(quad, quad), sqrtl(quad), cbrtl(quad);
extern quad powl(quad, quad), fabsl(quad), floorl(quad), ceill(quad), truncl(quad), roundl(quad), rintl(quad), fmodl(quad, quad);
extern quad tgammal(quad), lgammal(quad), lgammal_r(quad, int*), erfl(quad), hypotl(quad, quad), copysignl(quad, quad);
extern quad ldexpl(quad, int), scalbnl(quad, int), scalblnl(quad, long), frexpl(quad, int*), modfl(quad, quad*), fmal(quad, quad, quad);
extern quad nextafterl(quad, quad), nexttowardl(quad, quad), nanl(const char*), fmaxl(quad, quad), fminl(quad, quad), significandl(quad);
extern quad remainderl(quad, quad), remquol(quad, quad, int*), log2l(quad), log10l(quad), logbl(quad);
extern void sincosl(quad, quad*, quad*);
extern long lroundl(quad), lrintl(quad);
extern long long llroundl(quad), llrintl(quad);
extern int ilogbl(quad), __signbitl(quad);

int long_doubles(void) {
  CHECK(near(sinl(1.0L), 0.84147098480789650665250232163029899962256306079837L, 1));
  CHECK(near(cosl(1.0L), 0.54030230586813971740093660744297660373231042061792L, 1));
  CHECK(near(expl(1.0L), 2.71828182845904523536028747135266249775724709369995L, 1));
  CHECK(near(logl(2.0L), 0.69314718055994530941723212145817656807550013436026L, 1));
  CHECK(near(atanl(1.0L), 0.78539816339744830961566084581987572104929234984378L, 1));
  CHECK(near(atan2l(1.0L, -0.0L), 1.57079632679489661923132169163975144209858469968755L, 1));
  CHECK(near(sqrtl(2.0L), 1.41421356237309504880168872420969807856967187537695L, 1));
  CHECK(near(cbrtl(2.0L), 1.25992104989487316476721060727822835057025146470151L, 1));
  CHECK(near(tgammal(0.5L), 1.77245385090551602729816748334114518279754945612239L, 3));
  CHECK(near(lgammal(0.5L), 0.57236494292470008707171367567652935582364740645766L, 3));
  CHECK(near(erfl(1.0L), 0.84270079294971486934122063508260925929606699796630L, 2));
  CHECK(bits(powl(3.0L, 70.0L)) == bits(2503155504993241601315571986085849.0L));  // 3^70, exact in 113 bits
  CHECK(bits(hypotl(3.0L, 4.0L)) == bits(5.0L));
  CHECK(bits(log2l(1024.0L)) == bits(10.0L) && bits(log10l(1000.0L)) == bits(3.0L) && bits(logbl(10.0L)) == bits(3.0L));
  quad s, c;
  sincosl(1.0L, &s, &c);
  CHECK(bits(s) == bits(sinl(1.0L)) && bits(c) == bits(cosl(1.0L)));
  CHECK(bits(fabsl(-1.5L)) == bits(1.5L) && bits(copysignl(2.0L, -0.0L)) == bits(-2.0L));
  CHECK(bits(floorl(-1.5L)) == bits(-2.0L) && bits(ceill(-1.5L)) == bits(-1.0L) && bits(truncl(-1.5L)) == bits(-1.0L));
  CHECK(bits(roundl(2.5L)) == bits(3.0L) && bits(rintl(2.5L)) == bits(2.0L));
  // 2^62 + 1 needs more than a double.
  CHECK(lroundl(4611686018427387905.0L) == 4611686018427387905 && llroundl(-2.5L) == -3);
  CHECK(lrintl(4611686018427387905.0L) == 4611686018427387905 && llrintl(-2.5L) == -2);
  CHECK(bits(fmodl(10.0L, 3.0L)) == bits(1.0L) && bits(remainderl(11.0L, 3.0L)) == bits(-1.0L));
  int q = 0;
  CHECK(bits(remquol(1001.0L, 10.0L, &q)) == bits(1.0L) && q == 100);
  CHECK(bits(fmaxl(1.0L, nanl(""))) == bits(1.0L) && bits(fminl(1.0L, 2.0L)) == bits(1.0L));
  CHECK(bits(fmal(3.0L, 4.0L, 5.0L)) == bits(17.0L));
  int e = 0;
  CHECK(bits(frexpl(12.0L, &e)) == bits(0.75L) && e == 4);
  CHECK(bits(ldexpl(0.75L, 4)) == bits(12.0L) && bits(scalbnl(0.75L, 4)) == bits(12.0L) && bits(scalblnl(0.75L, 4)) == bits(12.0L));
  CHECK(bits(scalblnl(1.0L, 1L << 40)) == bits(__builtin_infl()) && bits(scalblnl(1.0L, -(1L << 40))) == 0);
  quad whole;
  CHECK(bits(modfl(-2.5L, &whole)) == bits(-0.5L) && bits(whole) == bits(-2.0L));
  CHECK(bits(nextafterl(1.0L, 2.0L)) == bits(1.0L) + 1 && bits(nexttowardl(1.0L, 0.0L)) == bits(1.0L) - 1);
  CHECK(ilogbl(10.0L) == 3 && ilogbl(0.0L) == -0x7fffffff && ilogbl(__builtin_infl()) == 0x7fffffff);
  CHECK(__signbitl(-0.0L) != 0 && __signbitl(0.0L) == 0 && bits(significandl(12.0L)) == bits(1.5L));
  int sign = 0;
  CHECK(near(lgammal_r(-0.5L, &sign), 1.26551212348464539648894579713470592389914754081791L, 4) && sign == -1);
  return 0;
}

extern double remquo(double, double, int*), scalb(double, double), significand(double), drem(double, double), scalbln(double, long);
extern float remquof(float, float, int*), scalbf(float, float), significandf(float), dremf(float, float), scalblnf(float, long);
extern double nexttoward(double, quad), nextafter(double, double);
extern float nexttowardf(float, quad);
extern int finite(double), finitef(float), ilogb(double), ilogbf(float), __signbit(double), __signbitf(float);
extern double lgamma(double), gamma(double), lgamma_r(double, int*), gamma_r(double, int*);
extern float lgammaf(float), gammaf(float), lgammaf_r(float, int*), gammaf_r(float, int*);
extern int signgam;
extern double j0(double), j1(double), jn(int, double), y0(double), y1(double), yn(int, double);
extern float j0f(float), j1f(float), jnf(int, float), y0f(float), y1f(float), ynf(int, float);

int old_functions(void) {
  int q = 0;
  CHECK(remquo(29.0, 10.0, &q) == -1.0 && q == 3);
  CHECK(remquo(-29.0, 10.0, &q) == 1.0 && q == -3);
  CHECK(remquo(25.0, 10.0, &q) == 5.0 && q == 2);    // a tie: the even quotient
  CHECK(remquo(35.0, -10.0, &q) == -5.0 && q == -4);
  CHECK(remquo(3.0, 10.0, &q) == 3.0 && q == 0 && remquo(7.0, 10.0, &q) == -3.0 && q == 1);
  CHECK(remquo(1e300, 3.0, &q) == drem(1e300, 3.0));
  CHECK(remquo(12345678.0, 1.0, &q) == 0.0 && q == 12345678);  // more than the 3 bits C asks for
  CHECK(remquo(4e-320, 1.5e-320, &q) == drem(4e-320, 1.5e-320) && q == 3);  // subnormal numbers
  CHECK(remquo(5.0, __builtin_inf(), &q) == 5.0 && q == 0);
  double none = remquo(1.0, 0.0, &q);
  CHECK(none != none);
  CHECK(remquof(29.0f, 10.0f, &q) == -1.0f && q == 3 && dremf(29.0f, 10.0f) == -1.0f && drem(5.0, 3.0) == -1.0);
  CHECK(scalb(3.0, 4.0) == 48.0 && scalbf(3.0f, -1.0f) == 1.5f && scalb(1.0, 1e9) == __builtin_inf());
  double half = scalb(1.0, 0.5);
  CHECK(half != half);
  CHECK(scalbln(3.0, 4) == 48.0 && scalblnf(3.0f, 4) == 48.0f && scalbln(1.0, -(1L << 40)) == 0.0);
  CHECK(significand(12.0) == 1.5 && significandf(-0.375f) == -1.5f && significand(0.0) == 0.0);
  CHECK(finite(1.0) && !finite(__builtin_inf()) && !finite(__builtin_nan("")) && finitef(1.0f) && !finitef(__builtin_inff()));
  CHECK(ilogb(10.0) == 3 && ilogb(0.0) == -0x7fffffff && ilogb(__builtin_nan("")) == 0x7fffffff && ilogbf(0.25f) == -2);
  CHECK(ilogb(4.9406564584124654e-324) == -1074 && __signbit(-1.0) && !__signbitf(1.0f));
  CHECK(nexttoward(1.0, 2.0L) == nextafter(1.0, 2.0) && nexttoward(1.0, 1.0L) == 1.0);
  // A direction no double holds: just above 1.
  CHECK(nexttoward(1.0, 1.0000000000000000000000000000000002L) == nextafter(1.0, 2.0));
  CHECK(nexttowardf(1.0f, 1.0000000000000000000000000000000002L) == 1.00000011920928955078125f);

  CHECK(neard(lgamma(-0.5), 1.2655121234846454) && signgam == -1);
  CHECK(neard(gamma(5.0), 3.1780538303479458) && signgam == 1);
  int sign = 0;
  CHECK(neard(lgamma_r(-1.5, &sign), 0.8600470153764810) && sign == 1 && signgam == 1);
  CHECK(neard(gamma_r(-2.5, &sign), -0.056243716497674054) && sign == -1);
  CHECK(nearf(lgammaf(0.5f), 0.5723649f) && nearf(gammaf(0.5f), 0.5723649f) && nearf(lgammaf_r(-0.5f, &sign), 1.2655121f) && sign == -1);
  CHECK(nearf(gammaf_r(0.5f, &sign), 0.5723649f) && sign == 1);

  CHECK(neard(j0(1.0), 0.76519768655796655) && neard(j1(1.0), 0.44005058574493352) && neard(jn(2, 1.0), 0.11490348493190049));
  CHECK(neard(y0(1.0), 0.088256964215676958) && neard(y1(1.0), -0.78121282130028872) && neard(yn(2, 1.0), -1.6506826068162544));
  CHECK(neard(yn(-1, 1.0), 0.78121282130028872) && y0(0.0) == -__builtin_inf());
  none = y1(-1.0);
  CHECK(none != none);
  CHECK(nearf(j0f(1.0f), 0.7651977f) && nearf(j1f(1.0f), 0.4400506f) && nearf(jnf(2, 1.0f), 0.1149035f));
  CHECK(nearf(y0f(1.0f), 0.0882570f) && nearf(y1f(1.0f), -0.7812128f) && nearf(ynf(2, 1.0f), -1.6506826f));
  return 0;
}

typedef double _Complex cd;
typedef float _Complex cf;
typedef long double _Complex cl;
extern cd csqrt(cd), cexp(cd), clog(cd), cpow(cd, cd), conj(cd), cproj(cd), csin(cd), cacos(cd), catanh(cd);
extern cf csqrtf(cf), cexpf(cf), clogf(cf), cpowf(cf, cf), conjf(cf), cprojf(cf), csinf(cf), cacosf(cf);
extern cl csqrtl(cl), cexpl(cl), clogl(cl), cpowl(cl, cl), conjl(cl), cprojl(cl), csinl(cl), cacosl(cl);
extern double cabs(cd), carg(cd), creal(cd), cimag(cd);
extern float cabsf(cf), cargf(cf), crealf(cf), cimagf(cf);
extern quad cabsl(cl), cargl(cl), creall(cl), cimagl(cl);
static cd z(double re, double im) { cd v; __real__ v = re; __imag__ v = im; return v; }
static cf zf(float re, float im) { cf v; __real__ v = re; __imag__ v = im; return v; }
static cl zl(quad re, quad im) { cl v; __real__ v = re; __imag__ v = im; return v; }
static int isz(cd v, double re, double im) { return neard(__real__ v, re) && neard(__imag__ v, im); }
static int iszf(cf v, float re, float im) { return nearf(__real__ v, re) && nearf(__imag__ v, im); }
static int iszl(cl v, quad re, quad im) { return near(__real__ v, re, 4) && near(__imag__ v, im, 4); }

int complex_numbers(void) {
  CHECK(isz(csqrt(z(3, 4)), 2, 1) && isz(conj(z(1, 2)), 1, -2) && isz(cexp(z(0, 1)), 0.54030230586813972, 0.84147098480789651));
  CHECK(isz(clog(z(0, 1)), 0, 1.5707963267948966) && isz(cpow(z(0, 1), z(2, 0)), -1, 0) && isz(cacos(z(0, 0)), 1.5707963267948966, 0));
  CHECK(isz(csin(z(0, 1)), 0, 1.1752011936438014) && isz(catanh(z(0.5, 0)), 0.54930614433405485, 0));
  CHECK(__real__ cproj(z(-__builtin_inf(), 1)) == __builtin_inf() && isz(cproj(z(1, 2)), 1, 2));
  CHECK(cabs(z(3, -4)) == 5 && neard(carg(z(0, 2)), 1.5707963267948966) && creal(z(6, 7)) == 6 && cimag(z(6, 7)) == 7);
  CHECK(iszf(csqrtf(zf(3, 4)), 2, 1) && iszf(conjf(zf(1, 2)), 1, -2) && iszf(cexpf(zf(0, 1)), 0.5403023f, 0.8414710f));
  CHECK(iszf(clogf(zf(0, 1)), 0, 1.5707963f) && iszf(cpowf(zf(0, 1), zf(2, 0)), -1, 0) && iszf(cacosf(zf(0, 0)), 1.5707963f, 0));
  CHECK(iszf(csinf(zf(0, 1)), 0, 1.1752012f) && iszf(cprojf(zf(1, 2)), 1, 2));
  CHECK(cabsf(zf(3, -4)) == 5 && nearf(cargf(zf(0, 2)), 1.5707963f) && crealf(zf(6, 7)) == 6 && cimagf(zf(6, 7)) == 7);
  CHECK(iszl(csqrtl(zl(3.0L, 4.0L)), 2.0L, 1.0L) && iszl(conjl(zl(1.0L, 2.0L)), 1.0L, -2.0L));
  CHECK(iszl(cexpl(zl(0.0L, 1.0L)), 0.54030230586813971740093660744297660373231042061792L, 0.84147098480789650665250232163029899962256306079837L));
  CHECK(iszl(clogl(zl(0.0L, 1.0L)), 0.0L, 1.57079632679489661923132169163975144209858469968755L));
  CHECK(near(creall(cpowl(zl(2.0L, 0.0L), zl(3.0L, 0.0L))), 8.0L, 8) && iszl(cprojl(zl(1.0L, 2.0L)), 1.0L, 2.0L));
  CHECK(iszl(csinl(zl(0.0L, 1.0L)), 0.0L, 1.17520119364380145688238185059560081515571798133410L));
  CHECK(near(creall(cacosl(zl(0.0L, 0.0L))), 1.57079632679489661923132169163975144209858469968755L, 1));
  CHECK(bits(cabsl(zl(3.0L, -4.0L))) == bits(5.0L) && bits(creall(zl(6.0L, 7.0L))) == bits(6.0L) && bits(cimagl(zl(6.0L, 7.0L))) == bits(7.0L));
  CHECK(near(cargl(zl(0.0L, 2.0L)), 1.57079632679489661923132169163975144209858469968755L, 1));
  return 0;
}

// fenv.h: bits/fenv_x86_64.h, bits/fenv_arm.h.
#if defined(__x86_64__)
typedef struct { uint32_t x87[7], mxcsr; } fenv_t;
enum { FE_INVALID = 1, FE_DIVBYZERO = 4, FE_OVERFLOW = 8, FE_INEXACT = 0x20, FE_UPWARD = 0x800, FE_TONEAREST = 0 };
#else
typedef struct { uint32_t fpcr, fpsr; } fenv_t;
enum { FE_INVALID = 1, FE_DIVBYZERO = 2, FE_OVERFLOW = 4, FE_INEXACT = 0x10, FE_UPWARD = 1, FE_TONEAREST = 0 };
#endif
typedef uint32_t fexcept_t;
extern const fenv_t __fe_dfl_env;
extern int feclearexcept(int), fetestexcept(int), feraiseexcept(int), fegetexceptflag(fexcept_t*, int), fesetexceptflag(const fexcept_t*, int);
extern int fegetenv(fenv_t*), fesetenv(const fenv_t*), feholdexcept(fenv_t*), feupdateenv(const fenv_t*), fegetround(void), fesetround(int);
extern int fegetexcept(void), fedisableexcept(int);

int floating_environment(void) {
  const int all = FE_INVALID | FE_DIVBYZERO | FE_OVERFLOW | FE_INEXACT;
  volatile double zero = 0, one = 1, three = 3, r;
  CHECK(fesetenv(&__fe_dfl_env) == 0 && fetestexcept(all) == 0 && fegetround() == FE_TONEAREST);
  r = one / zero;
  CHECK(fetestexcept(all) == FE_DIVBYZERO);
  r = one / three;
  CHECK(fetestexcept(all) == (FE_DIVBYZERO | FE_INEXACT) && fetestexcept(FE_INEXACT) == FE_INEXACT);
  fexcept_t flags = 0;
  CHECK(fegetexceptflag(&flags, FE_DIVBYZERO) == 0 && feclearexcept(all) == 0 && fetestexcept(all) == 0);
  CHECK(fesetexceptflag(&flags, all) == 0 && fetestexcept(all) == FE_DIVBYZERO);
  CHECK(feclearexcept(FE_DIVBYZERO) == 0 && feraiseexcept(FE_INVALID) == 0 && fetestexcept(all) == FE_INVALID);
  fenv_t saved;
  CHECK(fesetround(FE_UPWARD) == 0 && fegetenv(&saved) == 0 && fesetenv(&__fe_dfl_env) == 0);
  CHECK(fegetround() == FE_TONEAREST && fetestexcept(all) == 0);
  CHECK(fesetenv(&saved) == 0 && fegetround() == FE_UPWARD && fetestexcept(all) == FE_INVALID);
  CHECK(feholdexcept(&saved) == 0 && fetestexcept(all) == 0);
  r = one / zero;
  CHECK(feupdateenv(&saved) == 0 && fetestexcept(all) == (FE_INVALID | FE_DIVBYZERO) && fegetround() == FE_UPWARD);
  CHECK(fegetexcept() == 0 && fedisableexcept(all) == 0);
  (void)r;
  return fesetenv(&__fe_dfl_env) ? __LINE__ : 0;
}
