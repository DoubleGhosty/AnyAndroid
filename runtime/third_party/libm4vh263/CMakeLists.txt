# The MPEG-4 part 2 and H.263 decoder of PacketVideo, AOSP's (frameworks/av/media/module/codecs/m4v_h263/dec,
# android-17.0.0_r1; Apache 2.0: see NOTICE), built from the list of its Android.bp.
# framework-bridge/media_mpeg4_decoder.cpp calls it as C2SoftMpeg4Dec does. compat/: <log/log.h>.
# Third-party code: built without the project's warning flags (and -Werror).
add_library(aa_m4vh263 STATIC
  src/bitstream.cpp
  src/block_idct.cpp
  src/cal_dc_scaler.cpp
  src/combined_decode.cpp
  src/conceal.cpp
  src/datapart_decode.cpp
  src/dcac_prediction.cpp
  src/dec_pred_intra_dc.cpp
  src/get_pred_adv_b_add.cpp
  src/get_pred_outside.cpp
  src/idct.cpp
  src/idct_vca.cpp
  src/mb_motion_comp.cpp
  src/mb_utils.cpp
  src/packet_util.cpp
  src/post_filter.cpp
  src/pvdec_api.cpp
  src/scaling_tab.cpp
  src/vlc_decode.cpp
  src/vlc_dequant.cpp
  src/vlc_tab.cpp
  src/vop.cpp
  src/zigzag_tab.cpp)

# Android builds all its C++ with -ftrivial-auto-var-init=zero, and this library so that a signed overflow
# stops the codec's process; here it wraps.
target_compile_options(aa_m4vh263 PRIVATE -O2 -fwrapv -ftrivial-auto-var-init=zero)
target_include_directories(aa_m4vh263 PRIVATE src compat)
target_include_directories(aa_m4vh263 SYSTEM PUBLIC ${CMAKE_CURRENT_SOURCE_DIR}/include)
