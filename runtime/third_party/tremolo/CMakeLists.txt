# Tremolo 0.07, AOSP's copy (external/tremolo, android-17.0.0_r1; BSD-like: see NOTICE),
# built as AOSP's libvorbisidec (Android.bp) for x86: the same thirteen sources and cflags,
# -DONLY_C (no ARM assembly). MediaPlayer's Ogg Vorbis decoding
# (framework-bridge/media_decoder.cpp) calls it as C2SoftVorbisDec does.
#
# compat/: <endian.h> and liblog's <log/log.h>, which MinGW does not have.
# Third-party code: built without the project's warning flags (and -Werror).
add_library(aa_tremolo STATIC
  Tremolo/bitwise.c
  Tremolo/codebook.c
  Tremolo/dsp.c
  Tremolo/floor0.c
  Tremolo/floor1.c
  Tremolo/floor_lookup.c
  Tremolo/framing.c
  Tremolo/mapping0.c
  Tremolo/mdct.c
  Tremolo/misc.c
  Tremolo/res012.c
  Tremolo/treminfo.c
  Tremolo/vorbisfile.c)

target_compile_definitions(aa_tremolo PRIVATE ONLY_C _GNU_SOURCE)
target_compile_options(aa_tremolo PRIVATE -O2 -funsigned-char -Wno-unused-variable)
# ivorbisfile.h reaches os_types.h, hence compat/_G_config.h: both directories are public.
target_include_directories(aa_tremolo SYSTEM PUBLIC ${CMAKE_CURRENT_SOURCE_DIR}/Tremolo ${CMAKE_CURRENT_SOURCE_DIR}/compat)

set_target_properties(aa_tremolo PROPERTIES
  C_STANDARD 99
  C_STANDARD_REQUIRED ON
  C_EXTENSIONS ON)
