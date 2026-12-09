# Expat 2.7.1, AOSP's copy (external/expat, android-17.0.0_r1; MIT: see LICENSE
# and README.md), built as AOSP's libexpat (Android.bp): the same three sources,
# AOSP's single expat_config.h and its cflags. libcore's ExpatParser natives
# (framework-bridge/libcore_expat.cpp) call it as libjavacore calls libexpat.
#
# Third-party code: built without the project's warning flags (and -Werror).
add_library(aa_expat STATIC
  xmlparse.c
  xmlrole.c
  xmltok.c)

target_compile_definitions(aa_expat PRIVATE HAVE_EXPAT_CONFIG_H)
# XML_STATIC: no __declspec(dllimport) in expat_external.h on Windows.
target_compile_definitions(aa_expat PUBLIC XML_STATIC)
# libexpat's cflags (Android.bp): expat_config.h is read before any system
# header, so AOSP forces stdio.h first; -UWIN32_LEAN_AND_MEAN as for its Windows
# build.
target_compile_options(aa_expat PRIVATE -fno-strict-aliasing -include stdio.h -UWIN32_LEAN_AND_MEAN -Wno-format)

target_include_directories(aa_expat SYSTEM PUBLIC ${CMAKE_CURRENT_SOURCE_DIR})

set_target_properties(aa_expat PROPERTIES
  C_STANDARD 99
  C_STANDARD_REQUIRED ON
  C_EXTENSIONS ON)
