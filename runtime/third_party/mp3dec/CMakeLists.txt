# PacketVideo's MP3 decoder, AOSP's copy (frameworks/av media/module/codecs/mp3dec,
# android-17.0.0_r1; Apache 2.0: see NOTICE and patent_disclaimer.txt), built as AOSP's
# libstagefright_mp3dec (Android.bp) for x86: the same 29 sources, the C versions of the four
# that ARM replaces by assembly, OSCL_UNUSED_ARG as its cflags define it (compat/). MediaPlayer's and
# SoundPool's MP3 decoding (framework-bridge/media_decoder.cpp) calls it as C2SoftMp3Dec does.
#
# Third-party code: built without the project's warning flags (and -Werror).
add_library(aa_mp3dec STATIC
  src/pvmp3_normalize.cpp
  src/pvmp3_alias_reduction.cpp
  src/pvmp3_crc.cpp
  src/pvmp3_decode_header.cpp
  src/pvmp3_decode_huff_cw.cpp
  src/pvmp3_getbits.cpp
  src/pvmp3_dequantize_sample.cpp
  src/pvmp3_framedecoder.cpp
  src/pvmp3_get_main_data_size.cpp
  src/pvmp3_get_side_info.cpp
  src/pvmp3_get_scale_factors.cpp
  src/pvmp3_mpeg2_get_scale_data.cpp
  src/pvmp3_mpeg2_get_scale_factors.cpp
  src/pvmp3_mpeg2_stereo_proc.cpp
  src/pvmp3_huffman_decoding.cpp
  src/pvmp3_huffman_parsing.cpp
  src/pvmp3_tables.cpp
  src/pvmp3_imdct_synth.cpp
  src/pvmp3_mdct_6.cpp
  src/pvmp3_dct_6.cpp
  src/pvmp3_poly_phase_synthesis.cpp
  src/pvmp3_equalizer.cpp
  src/pvmp3_seek_synch.cpp
  src/pvmp3_stereo_proc.cpp
  src/pvmp3_reorder.cpp
  src/pvmp3_polyphase_filter_window.cpp
  src/pvmp3_mdct_18.cpp
  src/pvmp3_dct_9.cpp
  src/pvmp3_dct_16.cpp)

# compat/aa_mp3dec_defines.h: OSCL_UNUSED_ARG, a function-style define CMake cannot pass.
target_compile_options(aa_mp3dec PRIVATE -w -include ${CMAKE_CURRENT_SOURCE_DIR}/compat/aa_mp3dec_defines.h)
# libstagefright_mp3dec_headers exports include/ and src/ (pvmp3decoder_api.h includes src/).
target_include_directories(aa_mp3dec SYSTEM PUBLIC ${CMAKE_CURRENT_SOURCE_DIR}/include ${CMAKE_CURRENT_SOURCE_DIR}/src)
set_target_properties(aa_mp3dec PROPERTIES CXX_STANDARD 17 CXX_STANDARD_REQUIRED ON)
