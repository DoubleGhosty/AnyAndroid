# The AV1 decoder dav1d, AOSP's copy (external/libdav1d, android-17.0.0_r1; BSD: see COPYING), built as
# its Android.bp does for x86_64: C only (HAVE_ASM is 0 there too), the *_tmpl.c files once for 8 bits
# a sample and once for more. framework-bridge/media_dav1d_decoder.cpp calls it as C2SoftDav1dDec does.
# Third-party code: built without the project's warning flags (and -Werror).
set(AA_DAV1D_TEMPLATES
  src/cdef_apply_tmpl.c
  src/cdef_tmpl.c
  src/fg_apply_tmpl.c
  src/filmgrain_tmpl.c
  src/ipred_prepare_tmpl.c
  src/ipred_tmpl.c
  src/itx_tmpl.c
  src/lf_apply_tmpl.c
  src/loopfilter_tmpl.c
  src/looprestoration_tmpl.c
  src/lr_apply_tmpl.c
  src/mc_tmpl.c
  src/recon_tmpl.c)
foreach(bits 8 16)
  add_library(aa_dav1d_${bits}bit OBJECT ${AA_DAV1D_TEMPLATES})
  target_compile_definitions(aa_dav1d_${bits}bit PRIVATE BITDEPTH=${bits})
endforeach()

add_library(aa_dav1d STATIC
  src/cdf.c
  src/cpu.c
  src/ctx.c
  src/data.c
  src/decode.c
  src/dequant_tables.c
  src/getbits.c
  src/intra_edge.c
  src/itx_1d.c
  src/lf_mask.c
  src/lib.c
  src/log.c
  src/mem.c
  src/msac.c
  src/obu.c
  src/pal.c
  src/picture.c
  src/qm.c
  src/ref.c
  src/refmvs.c
  src/scan.c
  src/tables.c
  src/thread_task.c
  src/warpmv.c
  src/wedge.c
  src/win32/thread.c
  $<TARGET_OBJECTS:aa_dav1d_8bit>
  $<TARGET_OBJECTS:aa_dav1d_16bit>)

foreach(target aa_dav1d_8bit aa_dav1d_16bit aa_dav1d)
  target_compile_definitions(${target} PRIVATE _FILE_OFFSET_BITS=64 _ISOC99_SOURCE NDEBUG)
  # Android builds all its C with -ftrivial-auto-var-init=zero.
  target_compile_options(${target} PRIVATE -O3 -ffast-math -ftrivial-auto-var-init=zero)
  target_include_directories(${target} PRIVATE . include/common include/dav1d src config/x86_64)
  target_include_directories(${target} SYSTEM PUBLIC ${CMAKE_CURRENT_SOURCE_DIR}/include)
  set_target_properties(${target} PROPERTIES
    C_STANDARD 99
    C_STANDARD_REQUIRED ON
    C_EXTENSIONS ON)
endforeach()
