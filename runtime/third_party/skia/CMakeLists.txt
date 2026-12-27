# Skia, the version of Android 17 (AOSP external/skia, tag android-17.0.0_r1;
# BSD: see LICENSE), reduced to its CPU raster subset: core, effects, shaders,
# image filters, SkSL (runtime effects), path ops, utils, the FreeType font
# port, skcms, the WebP and GIF codecs, SkAnimatedImage and the WebP encoder.
# No GPU backend, other codec or encoder, PDF or SVG. Configured as Android
# configures it (aa-config/SkUserConfig.h). See README.md.
#
# Third-party code: built without the project's warning flags (and -Werror).
include(${CMAKE_CURRENT_SOURCE_DIR}/sources.cmake)

add_library(aa_skia STATIC ${AA_SKIA_SOURCES} ${AA_SKIA_HSW_SOURCES} aa-config/aa_skia_android.cpp)

target_compile_definitions(aa_skia
  PUBLIC SK_USER_CONFIG_HEADER="SkUserConfig.h"
  # As Android's build of skcms: the baseline color transforms only. No
  # [[musttail]]: skcms keeps it from clang on Windows (wrong code), not from
  # GCC 15, which refuses it there (vectors are passed by reference).
  PRIVATE SKIA_IMPLEMENTATION=1 SKCMS_DISABLE_HSW SKCMS_DISABLE_SKX SKCMS_HAS_MUSTTAIL=0
  # The formats SkCodec::MakeFromStream knows here (SkCodec.cpp, get_decoders).
  PRIVATE SK_CODEC_DECODES_WEBP SK_HAS_WUFFS_LIBRARY)
# SYSTEM: the project's -Wpedantic/-Wshadow do not apply to Skia's headers.
target_include_directories(aa_skia SYSTEM PUBLIC
  ${CMAKE_CURRENT_SOURCE_DIR}/aa-config
  ${CMAKE_CURRENT_SOURCE_DIR}
  ${CMAKE_CURRENT_SOURCE_DIR}/modules/skcms)
# aa_common: Skia's messages go to the project's log (aa-config/aa_skia_android.cpp).
target_include_directories(aa_skia PRIVATE ${AA_RUNTIME_DIR})
target_link_libraries(aa_skia PRIVATE aa_freetype aa_webp aa_wuffs $<LINK_ONLY:aa_common>)
target_compile_options(aa_skia PRIVATE -w)

# Haswell's raster pipeline, chosen at run time (SkOpts). GCC does not align
# the stack to 32 bytes on Windows (bug 54412): its aligned AVX moves become
# unaligned ones, which cost nothing on these processors.
set_source_files_properties(${AA_SKIA_HSW_SOURCES} PROPERTIES
  COMPILE_OPTIONS "-march=haswell;-Wa,-muse-unaligned-vector-move")

set_target_properties(aa_skia PROPERTIES
  CXX_STANDARD 20
  CXX_STANDARD_REQUIRED ON
  CXX_EXTENSIONS OFF)
