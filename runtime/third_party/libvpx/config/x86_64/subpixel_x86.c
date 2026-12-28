// The filters that vpx_subpixel_8t_intrin_{ssse3,avx2}.c and highbd_convolve_avx2.c take from libvpx's
// assembly (vpx_subpixel_8t_ssse3.asm, vpx_subpixel_bilinear_ssse3.asm, vpx_high_subpixel_8t_sse2.asm and
// vpx_high_subpixel_bilinear_sse2.asm, which need nasm), with intrinsics. Written for this project; not libvpx's.
//
// They give what vpx_dsp/vpx_convolve.c gives: the sum of the pixels by their taps, plus 64, divided by 128, within the
// pixels' range; "avg" is its mean with what is there, rounded up. Sums are of 32 bits: nothing overflows.
#include <tmmintrin.h>
#include <stddef.h>
#include <stdint.h>
#include <string.h>

#include "vpx_dsp/x86/convolve.h"

static inline __m128i load_bytes(const uint8_t *p, int width) {
  if (width == 8) return _mm_loadl_epi64((const __m128i *)p);
  int32_t four;
  memcpy(&four, p, 4);
  return _mm_cvtsi32_si128(four);
}

static inline void store_bytes(uint8_t *p, __m128i v, int width, int avg) {
  if (avg) v = _mm_avg_epu8(v, load_bytes(p, width));
  if (width == 8) {
    _mm_storel_epi64((__m128i *)p, v);
  } else {
    const int32_t four = _mm_cvtsi128_si32(v);
    memcpy(p, &four, 4);
  }
}

static inline __m128i tap_pair(const int16_t *filter, int first) {
  return _mm_set1_epi32((int32_t)((uint16_t)filter[first] | (uint32_t)(uint16_t)filter[first + 1] << 16));
}

// Two taps, filter[3] and filter[4], of 0 to 127: a sum fits 16 bits.
static inline __attribute__((always_inline)) void two_taps(const uint8_t *src, ptrdiff_t src_pitch, ptrdiff_t step, uint8_t *dst,
                                                           ptrdiff_t dst_pitch, uint32_t height, const int16_t *filter, int width,
                                                           int avg) {
  const __m128i taps = _mm_set1_epi16((int16_t)((uint8_t)filter[3] | (uint16_t)(uint8_t)filter[4] << 8));
  const __m128i half = _mm_set1_epi16(64);
  for (; height; --height, src += src_pitch, dst += dst_pitch) {
    if (width == 16) {
      const __m128i a = _mm_loadu_si128((const __m128i *)src), b = _mm_loadu_si128((const __m128i *)(src + step));
      const __m128i low = _mm_srai_epi16(_mm_add_epi16(_mm_maddubs_epi16(_mm_unpacklo_epi8(a, b), taps), half), 7);
      const __m128i high = _mm_srai_epi16(_mm_add_epi16(_mm_maddubs_epi16(_mm_unpackhi_epi8(a, b), taps), half), 7);
      __m128i out = _mm_packus_epi16(low, high);
      if (avg) out = _mm_avg_epu8(out, _mm_loadu_si128((const __m128i *)dst));
      _mm_storeu_si128((__m128i *)dst, out);
    } else {
      const __m128i both = _mm_unpacklo_epi8(load_bytes(src, width), load_bytes(src + step, width));
      const __m128i sum = _mm_srai_epi16(_mm_add_epi16(_mm_maddubs_epi16(both, taps), half), 7);
      store_bytes(dst, _mm_packus_epi16(sum, sum), width, avg);
    }
  }
}

// Eight taps, the fourth one on `src`; sixteen pixels are two times eight.
static inline __attribute__((always_inline)) void eight_taps(const uint8_t *src, ptrdiff_t src_pitch, ptrdiff_t step, uint8_t *dst,
                                                             ptrdiff_t dst_pitch, uint32_t height, const int16_t *filter,
                                                             int width, int avg) {
  const __m128i zero = _mm_setzero_si128(), half = _mm_set1_epi32(64);
  const __m128i taps[4] = { tap_pair(filter, 0), tap_pair(filter, 2), tap_pair(filter, 4), tap_pair(filter, 6) };
  const int part = width == 4 ? 4 : 8;
  for (; height; --height, src += src_pitch, dst += dst_pitch) {
    for (int x = 0; x < width; x += part) {
      __m128i low = half, high = half;
      for (int i = 0; i < 4; ++i) {
        const uint8_t *p = src + x + (2 * i - 3) * step;
        const __m128i both = _mm_unpacklo_epi8(load_bytes(p, part), load_bytes(p + step, part));
        low = _mm_add_epi32(low, _mm_madd_epi16(_mm_unpacklo_epi8(both, zero), taps[i]));
        high = _mm_add_epi32(high, _mm_madd_epi16(_mm_unpackhi_epi8(both, zero), taps[i]));
      }
      const __m128i sum = _mm_packs_epi32(_mm_srai_epi32(low, 7), _mm_srai_epi32(high, 7));
      store_bytes(dst + x, _mm_packus_epi16(sum, sum), part, avg);
    }
  }
}

// Four pixels of 10 or 12 bits, the taps from `first` on (2 or 8 of them).
static inline __attribute__((always_inline)) void highbd_four(const uint16_t *src, ptrdiff_t src_pitch, ptrdiff_t step, uint16_t *dst,
                                                              ptrdiff_t dst_pitch, unsigned int height, const int16_t *filter,
                                                              int first, int count, int bd, int avg) {
  const __m128i half = _mm_set1_epi32(64), zero = _mm_setzero_si128(), most = _mm_set1_epi16((int16_t)((1 << bd) - 1));
  for (; height; --height, src += src_pitch, dst += dst_pitch) {
    __m128i sum = half;
    for (int i = first; i < first + count; i += 2) {
      const uint16_t *p = src + (i - 3) * step;
      const __m128i both = _mm_unpacklo_epi16(_mm_loadl_epi64((const __m128i *)p), _mm_loadl_epi64((const __m128i *)(p + step)));
      sum = _mm_add_epi32(sum, _mm_madd_epi16(both, tap_pair(filter, i)));
    }
    sum = _mm_srai_epi32(sum, 7);
    __m128i out = _mm_min_epi16(_mm_max_epi16(_mm_packs_epi32(sum, sum), zero), most);
    if (avg) out = _mm_avg_epu16(out, _mm_loadl_epi64((const __m128i *)dst));
    _mm_storel_epi64((__m128i *)dst, out);
  }
}

#define FILTER(name, body, dir, step, width, suffix, avg)                                                                    \
  void vpx_filter_block1d##width##_##dir##name##_##suffix(const uint8_t *src, ptrdiff_t src_pitch, uint8_t *dst,             \
                                                          ptrdiff_t dst_pitch, uint32_t height, const int16_t *filter);     \
  void vpx_filter_block1d##width##_##dir##name##_##suffix(const uint8_t *src, ptrdiff_t src_pitch, uint8_t *dst,             \
                                                          ptrdiff_t dst_pitch, uint32_t height, const int16_t *filter) {    \
    body(src, src_pitch, step, dst, dst_pitch, height, filter, width, avg);                                                  \
  }

#define TWO_TAPS(width)                                  \
  FILTER(2, two_taps, h, 1, width, ssse3, 0)             \
  FILTER(2, two_taps, h, 1, width, avg_ssse3, 1)         \
  FILTER(2, two_taps, v, src_pitch, width, ssse3, 0)     \
  FILTER(2, two_taps, v, src_pitch, width, avg_ssse3, 1)
TWO_TAPS(4)
TWO_TAPS(8)
TWO_TAPS(16)

// The vertical filters are given the first of the eight rows, three above the pixel.
static inline __attribute__((always_inline)) void eight_rows(const uint8_t *src, ptrdiff_t src_pitch, ptrdiff_t step, uint8_t *dst,
                                                             ptrdiff_t dst_pitch, uint32_t height, const int16_t *filter,
                                                             int width, int avg) {
  eight_taps(src + 3 * src_pitch, src_pitch, step, dst, dst_pitch, height, filter, width, avg);
}

FILTER(8, eight_taps, h, 1, 16, ssse3, 0)
FILTER(8, eight_rows, v, src_pitch, 16, ssse3, 0)
FILTER(8, eight_rows, v, src_pitch, 4, ssse3, 0)
#define EIGHT_TAPS_AVG(width)                  \
  FILTER(8, eight_taps, h, 1, width, avg_ssse3, 1) \
  FILTER(8, eight_rows, v, src_pitch, width, avg_ssse3, 1)
EIGHT_TAPS_AVG(4)
EIGHT_TAPS_AVG(8)
EIGHT_TAPS_AVG(16)

#define HIGHBD_FILTER(dir, name, step, from, first, count, suffix, avg)                                                       \
  void vpx_highbd_filter_block1d4_##dir##name##_##suffix(const uint16_t *src, ptrdiff_t src_pitch, uint16_t *dst,             \
                                                         ptrdiff_t dst_pitch, unsigned int height, const int16_t *filter,    \
                                                         int bd);                                                            \
  void vpx_highbd_filter_block1d4_##dir##name##_##suffix(const uint16_t *src, ptrdiff_t src_pitch, uint16_t *dst,             \
                                                         ptrdiff_t dst_pitch, unsigned int height, const int16_t *filter,    \
                                                         int bd) {                                                           \
    highbd_four(src + (from), src_pitch, step, dst, dst_pitch, height, filter, first, count, bd, avg);                        \
  }
#define HIGHBD_FILTERS(suffix, avg)                                    \
  HIGHBD_FILTER(h, 2, 1, 0, 3, 2, suffix, avg)                         \
  HIGHBD_FILTER(v, 2, src_pitch, 0, 3, 2, suffix, avg)                 \
  HIGHBD_FILTER(h, 8, 1, 0, 0, 8, suffix, avg)                         \
  HIGHBD_FILTER(v, 8, src_pitch, 3 * src_pitch, 0, 8, suffix, avg)
HIGHBD_FILTERS(sse2, 0)
HIGHBD_FILTERS(avg_sse2, 1)
