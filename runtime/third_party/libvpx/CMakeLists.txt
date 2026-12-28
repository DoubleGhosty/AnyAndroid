# The VP8 and VP9 decoders of libvpx, AOSP's copy (external/libvpx, android-17.0.0_r1; BSD: see LICENSE),
# with what it has of x86 code in C (config/x86_64, see README.md). What the encoders alone use is not here.
# framework-bridge/media_vpx_decoder.cpp calls it as C2SoftVpxDec does.
# Third-party code: built without the project's warning flags (and -Werror).
add_library(aa_vpx STATIC
  config/x86_64/subpixel_x86.c
  vp8/common/alloccommon.c
  vp8/common/dequantize.c
  vp8/common/entropy.c
  vp8/common/entropymode.c
  vp8/common/entropymv.c
  vp8/common/extend.c
  vp8/common/filter.c
  vp8/common/findnearmv.c
  vp8/common/generic/systemdependent.c
  vp8/common/idct_blk.c
  vp8/common/idctllm.c
  vp8/common/loopfilter_filters.c
  vp8/common/mbpitch.c
  vp8/common/modecont.c
  vp8/common/quant_common.c
  vp8/common/reconinter.c
  vp8/common/reconintra.c
  vp8/common/reconintra4x4.c
  vp8/common/rtcd.c
  vp8/common/setupintrarecon.c
  vp8/common/vp8_loopfilter.c
  vp8/decoder/dboolhuff.c
  vp8/decoder/decodeframe.c
  vp8/decoder/decodemv.c
  vp8/decoder/detokenize.c
  vp8/decoder/onyxd_if.c
  vp8/decoder/threading.c
  vp8/vp8_dx_iface.c
  vp9/common/vp9_alloccommon.c
  vp9/common/vp9_blockd.c
  vp9/common/vp9_common_data.c
  vp9/common/vp9_entropy.c
  vp9/common/vp9_entropymode.c
  vp9/common/vp9_entropymv.c
  vp9/common/vp9_filter.c
  vp9/common/vp9_frame_buffers.c
  vp9/common/vp9_idct.c
  vp9/common/vp9_loopfilter.c
  vp9/common/vp9_pred_common.c
  vp9/common/vp9_quant_common.c
  vp9/common/vp9_reconinter.c
  vp9/common/vp9_reconintra.c
  vp9/common/vp9_rtcd.c
  vp9/common/vp9_scale.c
  vp9/common/vp9_scan.c
  vp9/common/vp9_seg_common.c
  vp9/common/vp9_thread_common.c
  vp9/common/vp9_tile_common.c
  vp9/common/x86/vp9_highbd_iht16x16_add_sse4.c
  vp9/common/x86/vp9_highbd_iht4x4_add_sse4.c
  vp9/common/x86/vp9_highbd_iht8x8_add_sse4.c
  vp9/common/x86/vp9_idct_intrin_sse2.c
  vp9/decoder/vp9_decodeframe.c
  vp9/decoder/vp9_decodemv.c
  vp9/decoder/vp9_decoder.c
  vp9/decoder/vp9_detokenize.c
  vp9/decoder/vp9_dsubexp.c
  vp9/decoder/vp9_job_queue.c
  vp9/vp9_dx_iface.c
  vp9/vp9_iface_common.c
  vpx/src/vpx_codec.c
  vpx/src/vpx_decoder.c
  vpx_dsp/bitreader.c
  vpx_dsp/bitreader_buffer.c
  vpx_dsp/intrapred.c
  vpx_dsp/inv_txfm.c
  vpx_dsp/loopfilter.c
  vpx_dsp/prob.c
  vpx_dsp/vpx_convolve.c
  vpx_dsp/vpx_dsp_rtcd.c
  vpx_dsp/x86/highbd_convolve_avx2.c
  vpx_dsp/x86/highbd_idct16x16_add_sse2.c
  vpx_dsp/x86/highbd_idct16x16_add_sse4.c
  vpx_dsp/x86/highbd_idct32x32_add_sse2.c
  vpx_dsp/x86/highbd_idct32x32_add_sse4.c
  vpx_dsp/x86/highbd_idct4x4_add_sse2.c
  vpx_dsp/x86/highbd_idct4x4_add_sse4.c
  vpx_dsp/x86/highbd_idct8x8_add_sse2.c
  vpx_dsp/x86/highbd_idct8x8_add_sse4.c
  vpx_dsp/x86/highbd_intrapred_intrin_sse2.c
  vpx_dsp/x86/highbd_intrapred_intrin_ssse3.c
  vpx_dsp/x86/highbd_loopfilter_sse2.c
  vpx_dsp/x86/inv_txfm_avx2.c
  vpx_dsp/x86/inv_txfm_sse2.c
  vpx_dsp/x86/inv_txfm_ssse3.c
  vpx_dsp/x86/loopfilter_avx2.c
  vpx_dsp/x86/loopfilter_sse2.c
  vpx_dsp/x86/vpx_subpixel_8t_intrin_avx2.c
  vpx_dsp/x86/vpx_subpixel_8t_intrin_ssse3.c
  vpx_mem/vpx_mem.c
  vpx_scale/generic/yv12config.c
  vpx_scale/generic/yv12extend.c
  vpx_scale/vpx_scale_rtcd.c
  vpx_util/vpx_thread.c)

target_compile_definitions(aa_vpx PRIVATE NDEBUG)
# Android builds all its C with -ftrivial-auto-var-init=zero.
target_compile_options(aa_vpx PRIVATE -O3 -ftrivial-auto-var-init=zero)
target_include_directories(aa_vpx PRIVATE config/x86_64)
# As in Android.bp; which one runs is chosen by the processor (*_rtcd.h).
set_source_files_properties(
  config/x86_64/subpixel_x86.c
  vpx_dsp/x86/highbd_intrapred_intrin_ssse3.c
  vpx_dsp/x86/inv_txfm_ssse3.c
  vpx_dsp/x86/vpx_subpixel_8t_intrin_ssse3.c
  PROPERTIES COMPILE_OPTIONS -mssse3)
set_source_files_properties(
  vp9/common/x86/vp9_highbd_iht16x16_add_sse4.c
  vp9/common/x86/vp9_highbd_iht4x4_add_sse4.c
  vp9/common/x86/vp9_highbd_iht8x8_add_sse4.c
  vpx_dsp/x86/highbd_idct16x16_add_sse4.c
  vpx_dsp/x86/highbd_idct32x32_add_sse4.c
  vpx_dsp/x86/highbd_idct4x4_add_sse4.c
  vpx_dsp/x86/highbd_idct8x8_add_sse4.c
  PROPERTIES COMPILE_OPTIONS -msse4.1)
set(avx2 -mavx2)
if(WIN32 AND CMAKE_C_COMPILER_ID STREQUAL "GNU")
  # GCC does not align the stack to 32 bytes on Windows (GCC bug 54412): unaligned moves, as fast.
  list(APPEND avx2 -Wa,-muse-unaligned-vector-move)
endif()
set_source_files_properties(
  vpx_dsp/x86/highbd_convolve_avx2.c
  vpx_dsp/x86/inv_txfm_avx2.c
  vpx_dsp/x86/loopfilter_avx2.c
  vpx_dsp/x86/vpx_subpixel_8t_intrin_avx2.c
  PROPERTIES COMPILE_OPTIONS "${avx2}")
target_include_directories(aa_vpx SYSTEM PUBLIC ${CMAKE_CURRENT_SOURCE_DIR})
if(WIN32)
  target_link_libraries(aa_vpx PRIVATE pthread)
endif()

set_target_properties(aa_vpx PROPERTIES
  C_STANDARD 99
  C_STANDARD_REQUIRED ON
  C_EXTENSIONS ON)
