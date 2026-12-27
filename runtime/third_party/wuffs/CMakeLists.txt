# Wuffs, the version of Android 17 (AOSP external/wuffs-mirror-release-c, tag android-17.0.0_r1;
# Apache 2.0: see LICENSE): the GIF decoder Skia's SkWuffsCodec calls, with the definitions of its
# Android.bp. See README.md.
#
# Third-party code: built without the project's warning flags (and -Werror).
add_library(aa_wuffs STATIC wuffs-v0.3.c)

target_compile_definitions(aa_wuffs PRIVATE WUFFS_IMPLEMENTATION WUFFS_CONFIG__MODULES WUFFS_CONFIG__MODULE__BASE
  WUFFS_CONFIG__MODULE__GIF WUFFS_CONFIG__MODULE__LZW)
target_compile_options(aa_wuffs PRIVATE -w)
target_include_directories(aa_wuffs SYSTEM PUBLIC ${CMAKE_CURRENT_SOURCE_DIR})
