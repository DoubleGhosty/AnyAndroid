# The H.265 decoder libhevc, AOSP's copy (external/libhevc, android-17.0.0_r1; Apache 2.0: see LICENSE),
# built as its Android.bp does for x86_64: with its SSSE3 and SSE4.2 intrinsics, without AVX2. The
# encoder is not here. framework-bridge/media_hevc_decoder.cpp calls it as C2SoftHevcDec does.
# Third-party code: built without the project's warning flags (and -Werror).
add_library(aa_hevc STATIC
  common/ihevc_buf_mgr.c
  common/ihevc_cabac_tables.c
  common/ihevc_chroma_intra_pred_filters.c
  common/ihevc_chroma_iquant_itrans_recon.c
  common/ihevc_chroma_iquant_recon.c
  common/ihevc_chroma_itrans_recon.c
  common/ihevc_chroma_itrans_recon_16x16.c
  common/ihevc_chroma_itrans_recon_8x8.c
  common/ihevc_chroma_recon.c
  common/ihevc_common_tables.c
  common/ihevc_deblk_edge_filter.c
  common/ihevc_deblk_tables.c
  common/ihevc_disp_mgr.c
  common/ihevc_dpb_mgr.c
  common/ihevc_inter_pred_filters.c
  common/ihevc_intra_pred_filters.c
  common/ihevc_iquant_itrans_recon.c
  common/ihevc_iquant_recon.c
  common/ihevc_itrans.c
  common/ihevc_itrans_recon.c
  common/ihevc_itrans_recon_16x16.c
  common/ihevc_itrans_recon_32x32.c
  common/ihevc_itrans_recon_8x8.c
  common/ihevc_mem_fns.c
  common/ihevc_padding.c
  common/ihevc_quant_tables.c
  common/ihevc_recon.c
  common/ihevc_sao.c
  common/ihevc_trans_tables.c
  common/ihevc_weighted_pred.c
  common/ithread.c
  common/x86/ihevc_16x16_itrans_recon_sse42_intr.c
  common/x86/ihevc_32x32_itrans_recon_sse42_intr.c
  common/x86/ihevc_chroma_intra_pred_filters_sse42_intr.c
  common/x86/ihevc_chroma_intra_pred_filters_ssse3_intr.c
  common/x86/ihevc_deblk_ssse3_intr.c
  common/x86/ihevc_inter_pred_filters_sse42_intr.c
  common/x86/ihevc_inter_pred_filters_ssse3_intr.c
  common/x86/ihevc_intra_pred_filters_sse42_intr.c
  common/x86/ihevc_intra_pred_filters_ssse3_intr.c
  common/x86/ihevc_itrans_recon_16x16_ssse3_intr.c
  common/x86/ihevc_itrans_recon_32x32_ssse3_intr.c
  common/x86/ihevc_itrans_recon_sse42_intr.c
  common/x86/ihevc_itrans_recon_ssse3_intr.c
  common/x86/ihevc_mem_fns_ssse3_intr.c
  common/x86/ihevc_padding_ssse3_intr.c
  common/x86/ihevc_sao_ssse3_intr.c
  common/x86/ihevc_tables_x86_intr.c
  common/x86/ihevc_weighted_pred_sse42_intr.c
  common/x86/ihevc_weighted_pred_ssse3_intr.c
  decoder/ihevcd_api.c
  decoder/ihevcd_bitstream.c
  decoder/ihevcd_boundary_strength.c
  decoder/ihevcd_cabac.c
  decoder/ihevcd_common_tables.c
  decoder/ihevcd_deblk.c
  decoder/ihevcd_decode.c
  decoder/ihevcd_fmt_conv.c
  decoder/ihevcd_get_mv.c
  decoder/ihevcd_ilf_padding.c
  decoder/ihevcd_inter_pred.c
  decoder/ihevcd_intra_pred_mode_prediction.c
  decoder/ihevcd_iquant_itrans_recon_ctb.c
  decoder/ihevcd_itrans_recon_dc.c
  decoder/ihevcd_job_queue.c
  decoder/ihevcd_mv_merge.c
  decoder/ihevcd_mv_pred.c
  decoder/ihevcd_nal.c
  decoder/ihevcd_parse_headers.c
  decoder/ihevcd_parse_residual.c
  decoder/ihevcd_parse_slice.c
  decoder/ihevcd_parse_slice_header.c
  decoder/ihevcd_process_slice.c
  decoder/ihevcd_ref_list.c
  decoder/ihevcd_sao.c
  decoder/ihevcd_utils.c
  decoder/ihevcd_version.c
  decoder/x86/ihevcd_fmt_conv_ssse3_intr.c
  decoder/x86/ihevcd_function_selector.c
  decoder/x86/ihevcd_function_selector_generic.c
  decoder/x86/ihevcd_function_selector_sse42.c
  decoder/x86/ihevcd_function_selector_ssse3.c
  decoder/x86/ihevcd_it_rec_dc_sse42_intr.c
  decoder/x86/ihevcd_it_rec_dc_ssse3_intr.c)

target_compile_definitions(aa_hevc PRIVATE _LIB DISABLE_SEI X86 DISABLE_AVX2 DEFAULT_ARCH=D_ARCH_X86_SSE42 NDEBUG)
# Android builds all its C with -ftrivial-auto-var-init=zero.
target_compile_options(aa_hevc PRIVATE -O3 -msse4.2 -mno-avx -ftrivial-auto-var-init=zero)
target_include_directories(aa_hevc PRIVATE common/x86 decoder/x86)
target_include_directories(aa_hevc SYSTEM PUBLIC ${CMAKE_CURRENT_SOURCE_DIR}/common ${CMAKE_CURRENT_SOURCE_DIR}/decoder)
if(WIN32)
  target_link_libraries(aa_hevc PRIVATE pthread)
endif()

set_target_properties(aa_hevc PROPERTIES
  C_STANDARD 99
  C_STANDARD_REQUIRED ON
  C_EXTENSIONS ON)
