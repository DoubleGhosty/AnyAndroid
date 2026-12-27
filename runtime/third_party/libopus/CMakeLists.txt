# The decoder of libopus, AOSP's copy (external/libopus, android-17.0.0_r1; BSD: see COPYING), built as
# its Android.bp does for x86_64: in fixed point, with the same definitions. What the encoder alone
# uses is not here, nor the SSE variants. framework-bridge/media_opus_decoder.cpp calls it as
# C2SoftOpusDec does.
# Third-party code: built without the project's warning flags (and -Werror).
add_library(aa_opus STATIC
  celt/bands.c
  celt/celt.c
  celt/celt_decoder.c
  celt/celt_lpc.c
  celt/cwrs.c
  celt/entcode.c
  celt/entdec.c
  celt/entenc.c
  celt/kiss_fft.c
  celt/laplace.c
  celt/mathops.c
  celt/mdct.c
  celt/modes.c
  celt/pitch.c
  celt/quant_bands.c
  celt/rate.c
  celt/vq.c
  silk/CNG.c
  silk/LPC_analysis_filter.c
  silk/LPC_fit.c
  silk/LPC_inv_pred_gain.c
  silk/NLSF2A.c
  silk/NLSF_decode.c
  silk/NLSF_stabilize.c
  silk/NLSF_unpack.c
  silk/PLC.c
  silk/bwexpander.c
  silk/bwexpander_32.c
  silk/code_signs.c
  silk/dec_API.c
  silk/decode_core.c
  silk/decode_frame.c
  silk/decode_indices.c
  silk/decode_parameters.c
  silk/decode_pitch.c
  silk/decode_pulses.c
  silk/decoder_set_fs.c
  silk/gain_quant.c
  silk/init_decoder.c
  silk/interpolate.c
  silk/lin2log.c
  silk/log2lin.c
  silk/pitch_est_tables.c
  silk/resampler.c
  silk/resampler_down2.c
  silk/resampler_down2_3.c
  silk/resampler_private_AR2.c
  silk/resampler_private_IIR_FIR.c
  silk/resampler_private_down_FIR.c
  silk/resampler_private_up2_HQ.c
  silk/resampler_rom.c
  silk/shell_coder.c
  silk/sort.c
  silk/stereo_MS_to_LR.c
  silk/stereo_decode_pred.c
  silk/sum_sqr_shift.c
  silk/table_LSF_cos.c
  silk/tables_LTP.c
  silk/tables_NLSF_CB_NB_MB.c
  silk/tables_NLSF_CB_WB.c
  silk/tables_gain.c
  silk/tables_other.c
  silk/tables_pitch_lag.c
  silk/tables_pulses_per_block.c
  src/extensions.c
  src/opus.c
  src/opus_decoder.c
  src/opus_multistream.c
  src/opus_multistream_decoder.c)

target_compile_definitions(aa_opus PRIVATE OPUS_BUILD FIXED_POINT USE_ALLOCA SIMD_EXTRA_ALLOC_BYTES=16
  HAVE_LRINT HAVE_LRINTF ENABLE_HARDENING)
target_compile_options(aa_opus PRIVATE -O2 -fno-math-errno)
target_include_directories(aa_opus PRIVATE src silk celt)
target_include_directories(aa_opus SYSTEM PUBLIC ${CMAKE_CURRENT_SOURCE_DIR}/include)

set_target_properties(aa_opus PROPERTIES
  C_STANDARD 99
  C_STANDARD_REQUIRED ON
  C_EXTENSIONS ON)
