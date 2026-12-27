# libwebp, the version of Android 17 (AOSP external/webp, tag android-17.0.0_r1; BSD: see COPYING):
# the decoder and the demultiplexer Skia's SkWebpCodec calls, the encoder and the multiplexer its
# SkWebpEncoder calls, built as its Android.bp does for x86_64: SSE2, and the SSE 4.1 and AVX2
# functions chosen at run time (VP8GetCPUInfo). See README.md.
#
# Third-party code: built without the project's warning flags (and -Werror).
add_library(aa_webp STATIC
  sharpyuv/sharpyuv.c
  sharpyuv/sharpyuv_cpu.c
  sharpyuv/sharpyuv_csp.c
  sharpyuv/sharpyuv_dsp.c
  sharpyuv/sharpyuv_gamma.c
  sharpyuv/sharpyuv_sse2.c
  src/dec/alpha_dec.c
  src/dec/buffer_dec.c
  src/dec/frame_dec.c
  src/dec/idec_dec.c
  src/dec/io_dec.c
  src/dec/quant_dec.c
  src/dec/tree_dec.c
  src/dec/vp8_dec.c
  src/dec/vp8l_dec.c
  src/dec/webp_dec.c
  src/demux/demux.c
  src/dsp/alpha_processing.c
  src/dsp/alpha_processing_sse2.c
  src/dsp/alpha_processing_sse41.c
  src/dsp/cost.c
  src/dsp/cost_sse2.c
  src/dsp/cpu.c
  src/dsp/dec.c
  src/dsp/dec_clip_tables.c
  src/dsp/dec_sse2.c
  src/dsp/dec_sse41.c
  src/dsp/enc.c
  src/dsp/enc_sse2.c
  src/dsp/enc_sse41.c
  src/dsp/filters.c
  src/dsp/filters_sse2.c
  src/dsp/lossless.c
  src/dsp/lossless_avx2.c
  src/dsp/lossless_enc.c
  src/dsp/lossless_enc_avx2.c
  src/dsp/lossless_enc_sse2.c
  src/dsp/lossless_enc_sse41.c
  src/dsp/lossless_sse2.c
  src/dsp/lossless_sse41.c
  src/dsp/rescaler.c
  src/dsp/rescaler_sse2.c
  src/dsp/ssim.c
  src/dsp/ssim_sse2.c
  src/dsp/upsampling.c
  src/dsp/upsampling_sse2.c
  src/dsp/upsampling_sse41.c
  src/dsp/yuv.c
  src/dsp/yuv_sse2.c
  src/dsp/yuv_sse41.c
  src/enc/alpha_enc.c
  src/enc/analysis_enc.c
  src/enc/backward_references_cost_enc.c
  src/enc/backward_references_enc.c
  src/enc/config_enc.c
  src/enc/cost_enc.c
  src/enc/filter_enc.c
  src/enc/frame_enc.c
  src/enc/histogram_enc.c
  src/enc/iterator_enc.c
  src/enc/near_lossless_enc.c
  src/enc/picture_csp_enc.c
  src/enc/picture_enc.c
  src/enc/picture_psnr_enc.c
  src/enc/picture_rescale_enc.c
  src/enc/picture_tools_enc.c
  src/enc/predictor_enc.c
  src/enc/quant_enc.c
  src/enc/syntax_enc.c
  src/enc/token_enc.c
  src/enc/tree_enc.c
  src/enc/vp8l_enc.c
  src/enc/webp_enc.c
  src/mux/anim_encode.c
  src/mux/muxedit.c
  src/mux/muxinternal.c
  src/mux/muxread.c
  src/utils/bit_reader_utils.c
  src/utils/bit_writer_utils.c
  src/utils/color_cache_utils.c
  src/utils/filters_utils.c
  src/utils/huffman_encode_utils.c
  src/utils/huffman_utils.c
  src/utils/palette.c
  src/utils/quant_levels_dec_utils.c
  src/utils/quant_levels_utils.c
  src/utils/random_utils.c
  src/utils/rescaler_utils.c
  src/utils/thread_utils.c
  src/utils/utils.c
)

target_compile_definitions(aa_webp PRIVATE WEBP_HAVE_AVX2 WEBP_HAVE_SSE41 WEBP_SWAP_16BIT_CSP WEBP_USE_THREAD)
target_compile_options(aa_webp PRIVATE -O2 -w)
target_include_directories(aa_webp PRIVATE ${CMAKE_CURRENT_SOURCE_DIR})
target_include_directories(aa_webp SYSTEM PUBLIC ${CMAKE_CURRENT_SOURCE_DIR}/src)

set_source_files_properties(
  src/dsp/alpha_processing_sse41.c src/dsp/dec_sse41.c src/dsp/enc_sse41.c src/dsp/lossless_enc_sse41.c
  src/dsp/lossless_sse41.c src/dsp/upsampling_sse41.c src/dsp/yuv_sse41.c
  PROPERTIES COMPILE_OPTIONS "-msse4.1")
# GCC does not align the stack to 32 bytes on Windows (bug 54412): the aligned AVX moves become
# unaligned ones, as for Skia's Haswell unit.
set_source_files_properties(src/dsp/lossless_avx2.c src/dsp/lossless_enc_avx2.c
  PROPERTIES COMPILE_OPTIONS "-mavx2;-Wa,-muse-unaligned-vector-move")

set_target_properties(aa_webp PROPERTIES
  C_STANDARD 99
  C_STANDARD_REQUIRED ON
  C_EXTENSIONS ON)
