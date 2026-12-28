# Android x86_64 shared objects for the unit tests of runtime/elf (test_elf.cpp), built from the
# C sources here by clang and lld for x86_64-linux-android26 without the NDK (-nostdlib: their
# imports are resolved by the loader). The repository keeps no binaries; the libraries are built
# in the build directory (AA_ELF_TEST_DIR).
find_program(AA_CLANG clang REQUIRED)
find_program(AA_LLD ld.lld REQUIRED)
set(AA_ELF_TEST_DIR ${CMAKE_CURRENT_BINARY_DIR} PARENT_SCOPE)
set(flags --target=x86_64-linux-android26 -fPIC -O2 -nostdlib -shared -fuse-ld=lld -Wl,-z,max-page-size=16384)
set(outputs)
function(aa_elf_test_lib out)
  cmake_parse_arguments(A "" "" "SOURCES;OPTIONS;DEPENDS" ${ARGN})
  set(lib ${CMAKE_CURRENT_BINARY_DIR}/${out})
  set(srcs)
  foreach(s ${A_SOURCES})
    list(APPEND srcs ${CMAKE_CURRENT_SOURCE_DIR}/${s})
  endforeach()
  add_custom_command(OUTPUT ${lib}
    COMMAND ${AA_CLANG} ${flags} -Wl,-soname,${out} ${A_OPTIONS} ${srcs} -o ${lib}
    DEPENDS ${srcs} ${A_DEPENDS}
    WORKING_DIRECTORY ${CMAKE_CURRENT_BINARY_DIR}
    COMMENT "clang : ${out}"
    VERBATIM)
  set(outputs ${outputs} ${lib} PARENT_SCOPE)
endfunction()
set(dep ${CMAKE_CURRENT_BINARY_DIR}/libaa_elfdep.so)
aa_elf_test_lib(libaa_elfdep.so SOURCES dep.c)
aa_elf_test_lib(libaa_elftest.so SOURCES test.c DEPENDS ${dep}
  OPTIONS -Wl,--pack-dyn-relocs=android -Wl,--hash-style=gnu ${dep})
aa_elf_test_lib(libaa_elftest_relr.so SOURCES test.c DEPENDS ${dep}
  OPTIONS -Wl,--pack-dyn-relocs=relr -Wl,--hash-style=sysv ${dep})
aa_elf_test_lib(libaa_elftest_rela.so SOURCES test.c DEPENDS ${dep}
  OPTIONS -Wl,--pack-dyn-relocs=none -Wl,--hash-style=both -Wl,-z,lazy ${dep})
aa_elf_test_lib(libaa_elfunresolved.so SOURCES unresolved.c)
aa_elf_test_lib(libaa_ifunctest.so SOURCES ifunc.c)
aa_elf_test_lib(libaa_hostfault.so SOURCES host_fault.c)
# Libraries linked together (linked_group.h), for both ABIs: a stand-in of each, with its DT_SONAME, is what the others
# are linked against, as they need each other.
foreach(arch x86_64 aarch64)
  set(link ${AA_CLANG} --target=${arch}-linux-android29 -fPIC -O2 -fsemantic-interposition -nostdlib -shared -fuse-ld=lld)
  set(prefix libaa_)
  if(arch STREQUAL "aarch64")
    set(prefix libaa_arm64)
  endif()
  set(dir ${CMAKE_CURRENT_BINARY_DIR}/stand_ins_${arch})
  set(stand_ins)
  foreach(name left right)
    set(stub ${dir}/${prefix}link${name}.so)
    add_custom_command(OUTPUT ${stub}
      COMMAND ${CMAKE_COMMAND} -E make_directory ${dir}
      COMMAND ${link} -Wl,-soname,${prefix}link${name}.so ${CMAKE_CURRENT_SOURCE_DIR}/empty.c -o ${stub}
      DEPENDS ${CMAKE_CURRENT_SOURCE_DIR}/empty.c
      COMMENT "clang : ${prefix}link${name}.so (vide)"
      VERBATIM)
    list(APPEND stand_ins ${stub})
  endforeach()
  list(GET stand_ins 0 left)
  list(GET stand_ins 1 right)
  set(soname -Wl,-soname,${prefix}linkprovider.so)
  # The forms of the provider that the users are linked against: with the version ONE alone, THREE, or none.
  foreach(form old next bare)
    set(script -Wl,--version-script,${CMAKE_CURRENT_SOURCE_DIR}/provider_${form}.map)
    set(depends ${CMAKE_CURRENT_SOURCE_DIR}/provider_${form}.map)
    if(form STREQUAL "bare")
      set(script)
      set(depends)
    endif()
    set(provider_${form} ${dir}/provider_${form}.so)
    add_custom_command(OUTPUT ${provider_${form}}
      COMMAND ${CMAKE_COMMAND} -E make_directory ${dir}
      COMMAND ${link} -DPROVIDER_OLD ${soname} ${script} -Wl,--undefined-version ${CMAKE_CURRENT_SOURCE_DIR}/linker.c -o ${provider_${form}}
      DEPENDS ${CMAKE_CURRENT_SOURCE_DIR}/linker.c ${depends}
      COMMENT "clang : provider_${form}.so (${arch})"
      VERBATIM)
  endforeach()
  set(provider_new ${CMAKE_CURRENT_BINARY_DIR}/${prefix}linkprovider.so)
  set(options_root ROOT ${left} ${right})
  set(options_root_global ROOT -Wl,-z,global ${left} ${right})
  set(options_left LEFT ${right})
  set(options_right RIGHT ${left})
  set(options_alone ALONE)
  set(options_counter COUNTER)
  set(options_cfi CFI -flto -fsanitize=cfi-icall -fsanitize-cfi-cross-dso -fno-sanitize-ignorelist)
  set(options_provider PROVIDER -Wl,--version-script,${CMAKE_CURRENT_SOURCE_DIR}/provider.map)
  set(options_user_old USER ${provider_old})
  set(options_user_new USER ${provider_new})
  set(options_user_next USER ${provider_next})
  set(options_user_bare USER ${provider_bare})
  foreach(name root root_global left right alone counter cfi provider user_old user_new user_next user_bare)
    set(options ${options_${name}})
    list(POP_FRONT options which)
    set(depends ${options})
    list(FILTER depends EXCLUDE REGEX "^-")
    set(out ${CMAKE_CURRENT_BINARY_DIR}/${prefix}link${name}.so)
    add_custom_command(OUTPUT ${out}
      COMMAND ${link} -D${which} -Wl,-soname,${prefix}link${name}.so -Wl,--no-as-needed ${CMAKE_CURRENT_SOURCE_DIR}/linker.c ${options} -o ${out}
      DEPENDS ${CMAKE_CURRENT_SOURCE_DIR}/linker.c ${CMAKE_CURRENT_SOURCE_DIR}/provider.map ${depends}
      COMMENT "clang : ${prefix}link${name}.so"
      VERBATIM)
    list(APPEND outputs ${out})
  endforeach()
endforeach()
# The bionic shims' test library (test_bionic.cpp). It is linked against empty stand-ins of the
# system libraries, built in a subdirectory, so that its DT_NEEDED names them as an NDK library's
# does; they are never loaded (the shims stand for them).
set(system_libs)
foreach(name c m dl log)
  set(stub ${CMAKE_CURRENT_BINARY_DIR}/system/lib${name}.so)
  add_custom_command(OUTPUT ${stub}
    COMMAND ${CMAKE_COMMAND} -E make_directory ${CMAKE_CURRENT_BINARY_DIR}/system
    COMMAND ${AA_CLANG} ${flags} -Wl,-soname,lib${name}.so ${CMAKE_CURRENT_SOURCE_DIR}/empty.c -o ${stub}
    DEPENDS ${CMAKE_CURRENT_SOURCE_DIR}/empty.c
    COMMENT "clang : lib${name}.so (vide)"
    VERBATIM)
  list(APPEND system_libs ${stub})
endforeach()
aa_elf_test_lib(libaa_bionictest.so SOURCES bionic.c DEPENDS ${system_libs}
  OPTIONS -fno-stack-protector -Wno-format -Wl,--no-as-needed ${system_libs})
# The shims beyond the basics (locales, wide characters, sscanf, directories...), built as the NDK
# builds (stack protector).
aa_elf_test_lib(libaa_posixtest.so SOURCES posix.c DEPENDS ${system_libs}
  OPTIONS -fstack-protector-strong -Wno-format -Wl,--no-as-needed ${system_libs})
# What Chromium's Cronet needs (eventfd, epoll, timerfd, condition variables on CLOCK_MONOTONIC,
# fnmatch, _ctype_...), built as the NDK builds (stack protector).
aa_elf_test_lib(libaa_eventstest.so SOURCES events.c DEPENDS ${system_libs}
  OPTIONS -fstack-protector-strong -Wno-format -Wl,--no-as-needed ${system_libs})
# libz.so (streams, gzip files) and scanf on streams.
aa_elf_test_lib(libaa_compresstest.so SOURCES compress.c DEPENDS ${system_libs}
  OPTIONS -fstack-protector-strong -Wno-format -Wl,--no-as-needed ${system_libs})
# regex.h, umask and exec.
aa_elf_test_lib(libaa_regextest.so SOURCES regex.c DEPENDS ${system_libs}
  OPTIONS -fstack-protector-strong -Wl,--no-as-needed ${system_libs})
# The rest of libm: long double, complex numbers, fenv.h.
foreach(lib libc stdio time threads misc users files signals children dl dns platform android network unwind)
  set(tables)
  if(lib STREQUAL "unwind")
    set(tables -fexceptions)  # landing pads for the cleanups
  endif()
  aa_elf_test_lib(libaa_ndk_${lib}test.so SOURCES ndk_${lib}.c DEPENDS ${system_libs}
    OPTIONS -fno-builtin -fno-emulated-tls ${tables} -Wl,--no-as-needed ${system_libs})
endforeach()
aa_elf_test_lib(libaa_ndk_mathtest.so SOURCES ndk_math.c DEPENDS ${system_libs}
  OPTIONS -fno-builtin -Wl,--no-as-needed ${system_libs})
# ELF TLS and bionic's %fs slots (test_elf_tls.cpp): with a stack protector in every function.
aa_elf_test_lib(libaa_elftls.so SOURCES tls.c OPTIONS -fno-emulated-tls -fstack-protector-all)
aa_elf_test_lib(libaa_elftls_ie.so SOURCES tls_ie.c OPTIONS -fno-emulated-tls)
set(tls_dep ${CMAKE_CURRENT_BINARY_DIR}/libaa_elftls_dep.so)
aa_elf_test_lib(libaa_elftls_dep.so SOURCES tls_dep.c OPTIONS -fno-emulated-tls)
aa_elf_test_lib(libaa_elftls_user.so SOURCES tls_user.c DEPENDS ${tls_dep} OPTIONS -fno-emulated-tls ${tls_dep})
# With microG's GmsCore APK (optional input, AA_MICROG_GMS): its lib/x86_64/libc++_shared.so,
# the NDK's own, compiled by Google, and a C++ library linked against it (cxx_exceptions.cpp).
# WebView2's loader (WebView2Loader.dll of the NuGet package Microsoft.Web.WebView2, ADR-010):
# the WebView e2e (Browser2) when set.
set(AA_WEBVIEW2_LOADER "" CACHE FILEPATH "WebView2Loader.dll x64 (tests WebView facultatifs, ADR-010)")
set(AA_MICROG_GMS "" CACHE FILEPATH "APK GmsCore de microG (tests G4 facultatifs : vrais .so du NDK)")
if(AA_MICROG_GMS)
  set(gms_dir ${CMAKE_CURRENT_BINARY_DIR}/gms)
  set(libcxx ${gms_dir}/lib/x86_64/libc++_shared.so)
  add_custom_command(OUTPUT ${libcxx}
    COMMAND ${CMAKE_COMMAND} -E make_directory ${gms_dir}
    COMMAND ${CMAKE_COMMAND} -E chdir ${gms_dir} ${CMAKE_COMMAND} -E tar xf ${AA_MICROG_GMS} lib/x86_64/libc++_shared.so
    DEPENDS ${AA_MICROG_GMS}
    COMMENT "extraction : libc++_shared.so de GmsCore"
    VERBATIM)
  set(exc ${CMAKE_CURRENT_BINARY_DIR}/libaa_cxxexceptions.so)
  add_custom_command(OUTPUT ${exc}
    COMMAND ${AA_CLANG} ${flags} -Wl,-soname,libaa_cxxexceptions.so ${CMAKE_CURRENT_SOURCE_DIR}/cxx_exceptions.cpp
            ${libcxx} ${CMAKE_CURRENT_BINARY_DIR}/system/libc.so -o ${exc}
    DEPENDS ${CMAKE_CURRENT_SOURCE_DIR}/cxx_exceptions.cpp ${libcxx} ${CMAKE_CURRENT_BINARY_DIR}/system/libc.so
    COMMENT "clang : libaa_cxxexceptions.so"
    VERBATIM)
  list(APPEND outputs ${libcxx} ${exc})
  set(AA_GMS_LIBCXX ${libcxx} PARENT_SCOPE)
endif()
set(arm ${CMAKE_CURRENT_BINARY_DIR}/libaa_elfarm64.so)
add_custom_command(OUTPUT ${arm}
  COMMAND ${AA_CLANG} --target=aarch64-linux-android26 -fPIC -O2 -nostdlib -shared -fuse-ld=lld
          ${CMAKE_CURRENT_SOURCE_DIR}/dep.c -o ${arm}
  DEPENDS ${CMAKE_CURRENT_SOURCE_DIR}/dep.c
  COMMENT "clang : libaa_elfarm64.so"
  VERBATIM)
set(arm_calc ${CMAKE_CURRENT_BINARY_DIR}/libaa_arm64calc.so)
add_custom_command(OUTPUT ${arm_calc}
  COMMAND ${AA_CLANG} --target=aarch64-linux-android26 -fPIC -O2 -nostdlib -shared -fuse-ld=lld
          -Wl,-soname,libaa_arm64calc.so ${CMAKE_CURRENT_SOURCE_DIR}/arm64_calc.c -o ${arm_calc}
  DEPENDS ${CMAKE_CURRENT_SOURCE_DIR}/arm64_calc.c
  COMMENT "clang : libaa_arm64calc.so"
  VERBATIM)
set(arm_imports ${CMAKE_CURRENT_BINARY_DIR}/libaa_arm64imports.so)
add_custom_command(OUTPUT ${arm_imports}
  COMMAND ${AA_CLANG} --target=aarch64-linux-android26 -fPIC -O2 -nostdlib -shared -fuse-ld=lld
          -fno-builtin -Wl,-soname,libaa_arm64imports.so ${CMAKE_CURRENT_SOURCE_DIR}/arm64_imports.c -o ${arm_imports}
  DEPENDS ${CMAKE_CURRENT_SOURCE_DIR}/arm64_imports.c
  COMMENT "clang : libaa_arm64imports.so"
  VERBATIM)
set(arm_callbacks ${CMAKE_CURRENT_BINARY_DIR}/libaa_arm64callbacks.so)
add_custom_command(OUTPUT ${arm_callbacks}
  COMMAND ${AA_CLANG} --target=aarch64-linux-android29 -fPIC -O2 -nostdlib -shared -fuse-ld=lld
          -fno-builtin -fstack-protector-all -Wl,-soname,libaa_arm64callbacks.so
          ${CMAKE_CURRENT_SOURCE_DIR}/arm64_callbacks.c -o ${arm_callbacks}
  DEPENDS ${CMAKE_CURRENT_SOURCE_DIR}/arm64_callbacks.c
  COMMENT "clang : libaa_arm64callbacks.so"
  VERBATIM)
set(arm_atomics ${CMAKE_CURRENT_BINARY_DIR}/libaa_arm64atomics.so)
add_custom_command(OUTPUT ${arm_atomics}
  COMMAND ${AA_CLANG} --target=aarch64-linux-android29 -fPIC -O2 -nostdlib -shared -fuse-ld=lld
          -fno-builtin -march=armv8-a -mno-outline-atomics -Wl,-soname,libaa_arm64atomics.so
          ${CMAKE_CURRENT_SOURCE_DIR}/arm64_atomics.c -o ${arm_atomics}
  DEPENDS ${CMAKE_CURRENT_SOURCE_DIR}/arm64_atomics.c
  COMMENT "clang : libaa_arm64atomics.so"
  VERBATIM)
set(arm_abi)
foreach(source arm64_abi.c arm64_faults.c ifunc.c)
  string(REGEX REPLACE "^arm64_|[.]c$" "" lib ${source})
  set(out ${CMAKE_CURRENT_BINARY_DIR}/libaa_arm64${lib}.so)
  set(source ${CMAKE_CURRENT_SOURCE_DIR}/${source})
  add_custom_command(OUTPUT ${out}
    COMMAND ${AA_CLANG} --target=aarch64-linux-android29 -fPIC -O2 -nostdlib -shared -fuse-ld=lld
            -fno-builtin -mno-outline-atomics -Wl,-soname,libaa_arm64${lib}.so ${source} -o ${out}
    DEPENDS ${source}
    COMMENT "clang : libaa_arm64${lib}.so"
    VERBATIM)
  list(APPEND arm_abi ${out})
endforeach()
# The checks of libz, scanf, regex.h and libm again, called through the translator.
set(arm_libc)
foreach(lib compress regex ndk_math ndk_libc ndk_stdio ndk_time ndk_threads ndk_misc ndk_users ndk_files ndk_signals ndk_children ndk_dl ndk_dns ndk_platform ndk_android ndk_network ndk_unwind)
  set(tables)
  if(lib STREQUAL "ndk_unwind")
    set(tables -fexceptions)
  endif()
  set(out ${CMAKE_CURRENT_BINARY_DIR}/libaa_arm64${lib}.so)
  add_custom_command(OUTPUT ${out}
    COMMAND ${AA_CLANG} --target=aarch64-linux-android29 -fPIC -O2 -nostdlib -shared -fuse-ld=lld
            -fno-builtin -mno-outline-atomics ${tables} -Wno-format -Wl,-soname,libaa_arm64${lib}.so ${CMAKE_CURRENT_SOURCE_DIR}/${lib}.c -o ${out}
    DEPENDS ${CMAKE_CURRENT_SOURCE_DIR}/${lib}.c
    COMMENT "clang : libaa_arm64${lib}.so"
    VERBATIM)
  list(APPEND arm_libc ${out})
endforeach()
# A dynamic executable (PIE with PT_INTERP, as the NDK links one) for UNIXProcess.forkAndExec and
# elf-exec (e2e-host-exec, e2e-host-exec-arm64): exec_echo_<abi>, linked against a stand-in of
# libc.so (exec_libc.c) of its ABI for its DT_NEEDED.
set(exec_outputs)
foreach(abi x86_64 arm64)
  if(abi STREQUAL "x86_64")
    set(target x86_64-linux-android26)
  else()
    set(target aarch64-linux-android26)
  endif()
  set(stub_dir ${CMAKE_CURRENT_BINARY_DIR}/exec-${abi})
  set(stub ${stub_dir}/libc.so)
  set(exe ${CMAKE_CURRENT_BINARY_DIR}/exec_echo_${abi})
  add_custom_command(OUTPUT ${stub}
    COMMAND ${CMAKE_COMMAND} -E make_directory ${stub_dir}
    COMMAND ${AA_CLANG} --target=${target} -fPIC -O2 -nostdlib -shared -fuse-ld=lld -w -fno-builtin
            -Wl,-soname,libc.so ${CMAKE_CURRENT_SOURCE_DIR}/exec_libc.c -o ${stub}
    DEPENDS ${CMAKE_CURRENT_SOURCE_DIR}/exec_libc.c
    COMMENT "clang : libc.so (${abi}, pour exec_echo)"
    VERBATIM)
  add_custom_command(OUTPUT ${exe}
    COMMAND ${AA_CLANG} --target=${target} -fPIC -pie -O2 -nostdlib -fuse-ld=lld -fno-builtin
            -Wl,--dynamic-linker=/system/bin/linker64 -Wl,-z,max-page-size=16384 -Wl,--no-as-needed
            ${CMAKE_CURRENT_SOURCE_DIR}/exec_echo.c ${stub} -o ${exe}
    DEPENDS ${CMAKE_CURRENT_SOURCE_DIR}/exec_echo.c ${stub}
    COMMENT "clang : exec_echo_${abi}"
    VERBATIM)
  list(APPEND exec_outputs ${exe})
endforeach()
# The sound of native code (test_native_audio.cpp), its shared pictures (test_native_buffers.cpp) and its
# images (test_native_images.cpp), for both ABIs. Their imports of the platform's libraries are left undefined,
# as those of the libraries above.
foreach(lib ndk_opensles ndk_aaudio ndk_buffers ndk_images)
  aa_elf_test_lib(libaa_${lib}test.so SOURCES ${lib}.c OPTIONS -fno-builtin -fstack-protector-strong)
  set(out ${CMAKE_CURRENT_BINARY_DIR}/libaa_arm64${lib}.so)
  add_custom_command(OUTPUT ${out}
    COMMAND ${AA_CLANG} --target=aarch64-linux-android29 -fPIC -O2 -nostdlib -shared -fuse-ld=lld
            -fno-builtin -Wl,-soname,libaa_arm64${lib}.so ${CMAKE_CURRENT_SOURCE_DIR}/${lib}.c -o ${out}
    DEPENDS ${CMAKE_CURRENT_SOURCE_DIR}/${lib}.c
    COMMENT "clang : libaa_arm64${lib}.so"
    VERBATIM)
  list(APPEND outputs ${out})
endforeach()
add_custom_target(aa_elf_test_libs ALL DEPENDS ${outputs} ${arm} ${arm_calc} ${arm_imports} ${arm_callbacks} ${arm_atomics} ${arm_abi} ${arm_libc}
                  ${exec_outputs})
