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
# ELF TLS and bionic's %fs slots (test_elf_tls.cpp): with a stack protector in every function.
aa_elf_test_lib(libaa_elftls.so SOURCES tls.c OPTIONS -fno-emulated-tls -fstack-protector-all)
aa_elf_test_lib(libaa_elftls_ie.so SOURCES tls_ie.c OPTIONS -fno-emulated-tls)
set(tls_dep ${CMAKE_CURRENT_BINARY_DIR}/libaa_elftls_dep.so)
aa_elf_test_lib(libaa_elftls_dep.so SOURCES tls_dep.c OPTIONS -fno-emulated-tls)
aa_elf_test_lib(libaa_elftls_user.so SOURCES tls_user.c DEPENDS ${tls_dep} OPTIONS -fno-emulated-tls ${tls_dep})
set(arm ${CMAKE_CURRENT_BINARY_DIR}/libaa_elfarm64.so)
add_custom_command(OUTPUT ${arm}
  COMMAND ${AA_CLANG} --target=aarch64-linux-android26 -fPIC -O2 -nostdlib -shared -fuse-ld=lld
          ${CMAKE_CURRENT_SOURCE_DIR}/dep.c -o ${arm}
  DEPENDS ${CMAKE_CURRENT_SOURCE_DIR}/dep.c
  COMMENT "clang : libaa_elfarm64.so"
  VERBATIM)
add_custom_target(aa_elf_test_libs ALL DEPENDS ${outputs} ${arm})
