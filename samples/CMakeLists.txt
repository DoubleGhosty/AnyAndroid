# Demo APKs, rebuilt from their text sources (AndroidManifest.xml + smali) by
# apkgen at build time: no Android SDK, no binary blobs in the repository.

set(AA_SAMPLES_DIR ${CMAKE_BINARY_DIR}/samples CACHE INTERNAL "Dossier des APK de démonstration")
set(outputs "")

function(aa_sample name)
  cmake_parse_arguments(S "" "DIR" "EXTRA_ARGS;DEPENDS" ${ARGN})
  # DIR: the sample's sources when they are another sample's (same app, other contents).
  if(NOT S_DIR)
    set(S_DIR ${name})
  endif()
  set(dir ${CMAKE_CURRENT_SOURCE_DIR}/${S_DIR})
  file(GLOB_RECURSE smali CONFIGURE_DEPENDS ${dir}/smali/*.smali)
  # Compiled resources (resources.arsc + binary layouts) when res/ exists.
  set(res_args "")
  set(res_files "")
  if(IS_DIRECTORY ${dir}/res)
    file(GLOB_RECURSE res_files CONFIGURE_DEPENDS ${dir}/res/*.xml)
    set(res_args --res ${dir}/res)
  endif()
  # assets/: copied into the APK as they are (media files stored, as aapt does).
  set(asset_args "")
  set(asset_files "")
  if(IS_DIRECTORY ${dir}/assets)
    # A file.ext.hex is file.ext written as hexadecimal text; README.md files are notes.
    file(GLOB_RECURSE asset_files CONFIGURE_DEPENDS ${dir}/assets/*)
    list(FILTER asset_files EXCLUDE REGEX "README\\.md$")
    foreach(f ${asset_files})
      file(RELATIVE_PATH rel ${dir} ${f})
      string(REGEX REPLACE "\\.hex$" "" rel "${rel}")
      list(APPEND asset_args --asset ${f}=${rel})
    endforeach()
  endif()
  set(out ${AA_SAMPLES_DIR}/${name}.apk)
  add_custom_command(OUTPUT ${out}
    COMMAND apkgen build --manifest ${dir}/AndroidManifest.xml --smali ${dir}/smali ${res_args} ${asset_args} ${S_EXTRA_ARGS} -o ${out}
    DEPENDS apkgen ${dir}/AndroidManifest.xml ${smali} ${res_files} ${asset_files} ${S_DEPENDS}
    COMMENT "apkgen : ${name}.apk"
    VERBATIM)
  set(outputs ${outputs} ${out} PARENT_SCOPE)
endfunction()

aa_sample(hello-dex)
aa_sample(threads-demo)
aa_sample(libcore-demo)
aa_sample(zip-demo)
aa_sample(framework-demo)
aa_sample(platform-demo)
aa_sample(installer-demo)
aa_sample(basic-activity)
aa_sample(two-screens)
aa_sample(dialog-demo)
aa_sample(broadcast-demo)
aa_sample(bind-demo)
aa_sample(accounts-demo)
aa_sample(result-demo)
aa_sample(launchmode-demo)
aa_sample(pending-demo)
aa_sample(menu-demo)
aa_sample(rotation-demo)
aa_sample(tasks-demo)
aa_sample(sound-demo)
aa_sample(jobs-demo)
aa_sample(resources-demo)
aa_sample(net-demo)
aa_sample(permission-demo)
# native-lib: a real lib/x86_64/libnative.so (jni/native.c, G4), built by clang and lld for
# x86_64-linux-android26 without the NDK, against empty stand-ins of libc.so and liblog.so so that
# its DT_NEEDED names them; the arm64-v8a one stays a stub (not runnable yet). Built as the NDK
# builds: -fstack-protector-strong (bionic's guard at %fs:0x28, G4-J8), and ELF TLS for its
# __thread counter (-fno-emulated-tls, as from API 29: __tls_get_addr).
find_program(AA_CLANG clang REQUIRED)
set(native_dir ${CMAKE_CURRENT_BINARY_DIR}/native-lib)
set(native_flags --target=x86_64-linux-android26 -fPIC -O2 -nostdlib -shared -fuse-ld=lld
    -Wl,-z,max-page-size=16384 -fstack-protector-strong -fno-emulated-tls)
set(native_stubs)
foreach(name c log)
  set(stub ${native_dir}/system/lib${name}.so)
  add_custom_command(OUTPUT ${stub}
    COMMAND ${CMAKE_COMMAND} -E make_directory ${native_dir}/system
    COMMAND ${AA_CLANG} ${native_flags} -Wl,-soname,lib${name}.so ${CMAKE_CURRENT_SOURCE_DIR}/native-lib/jni/empty.c -o ${stub}
    DEPENDS ${CMAKE_CURRENT_SOURCE_DIR}/native-lib/jni/empty.c
    COMMENT "clang : lib${name}.so (vide)"
    VERBATIM)
  list(APPEND native_stubs ${stub})
endforeach()
set(native_so ${native_dir}/libnative.so)
add_custom_command(OUTPUT ${native_so}
  COMMAND ${AA_CLANG} ${native_flags} -Wl,-soname,libnative.so -Wl,--no-as-needed
          ${CMAKE_CURRENT_SOURCE_DIR}/native-lib/jni/native.c ${native_stubs} -o ${native_so}
  DEPENDS ${CMAKE_CURRENT_SOURCE_DIR}/native-lib/jni/native.c ${native_stubs}
  COMMENT "clang : libnative.so"
  VERBATIM)
aa_sample(native-lib DEPENDS ${native_so} EXTRA_ARGS
  --stub-lib lib/arm64-v8a/libnative.so:aarch64
  --asset ${native_so}=lib/x86_64/libnative.so)
# native-lib-arm64: the same application with only lib/arm64-v8a/libnative.so, the same jni/native.c
# built for aarch64-linux-android26, run by translation (ADR-013, -DAA_ARM64=ON).
if(AA_ARM64)
  set(arm_flags --target=aarch64-linux-android26 -fPIC -O2 -nostdlib -shared -fuse-ld=lld
      -Wl,-z,max-page-size=16384 -fstack-protector-strong -fno-emulated-tls)
  set(arm_stubs)
  foreach(name c log)
    set(stub ${native_dir}/arm64/system/lib${name}.so)
    add_custom_command(OUTPUT ${stub}
      COMMAND ${CMAKE_COMMAND} -E make_directory ${native_dir}/arm64/system
      COMMAND ${AA_CLANG} ${arm_flags} -Wl,-soname,lib${name}.so ${CMAKE_CURRENT_SOURCE_DIR}/native-lib/jni/empty.c -o ${stub}
      DEPENDS ${CMAKE_CURRENT_SOURCE_DIR}/native-lib/jni/empty.c
      COMMENT "clang : lib${name}.so arm64 (vide)"
      VERBATIM)
    list(APPEND arm_stubs ${stub})
  endforeach()
  set(arm_so ${native_dir}/arm64/libnative.so)
  add_custom_command(OUTPUT ${arm_so}
    COMMAND ${AA_CLANG} ${arm_flags} -Wl,-soname,libnative.so -Wl,--no-as-needed
            ${CMAKE_CURRENT_SOURCE_DIR}/native-lib/jni/native.c ${arm_stubs} -o ${arm_so}
    DEPENDS ${CMAKE_CURRENT_SOURCE_DIR}/native-lib/jni/native.c ${arm_stubs}
    COMMENT "clang : libnative.so arm64"
    VERBATIM)
  aa_sample(native-lib-arm64 DIR native-lib DEPENDS ${arm_so} EXTRA_ARGS
    --asset ${arm_so}=lib/arm64-v8a/libnative.so)
endif()

# GMS-like profile delivered as an app bundle: base + per-ABI config splits.
aa_sample(gms-profile)
set(gp ${CMAKE_CURRENT_SOURCE_DIR}/gms-profile/splits)
foreach(split x86_64 arm64_v8a)
  if(split STREQUAL "x86_64")
    set(lib lib/x86_64/libgmscore.so:x86_64)
  else()
    set(lib lib/arm64-v8a/libgmscore.so:aarch64)
  endif()
  set(out ${AA_SAMPLES_DIR}/split_config.${split}.apk)
  add_custom_command(OUTPUT ${out}
    COMMAND apkgen build --manifest ${gp}/config.${split}.xml --stub-lib ${lib} -o ${out}
    DEPENDS apkgen ${gp}/config.${split}.xml
    COMMENT "apkgen : split_config.${split}.apk"
    VERBATIM)
  list(APPEND outputs ${out})
endforeach()
add_custom_command(OUTPUT ${AA_SAMPLES_DIR}/gms-profile.apks
  COMMAND apkgen bundle -o ${AA_SAMPLES_DIR}/gms-profile.apks ${AA_SAMPLES_DIR}/gms-profile.apk
          ${AA_SAMPLES_DIR}/split_config.x86_64.apk ${AA_SAMPLES_DIR}/split_config.arm64_v8a.apk
  DEPENDS apkgen ${AA_SAMPLES_DIR}/gms-profile.apk ${AA_SAMPLES_DIR}/split_config.x86_64.apk
          ${AA_SAMPLES_DIR}/split_config.arm64_v8a.apk
  COMMENT "apkgen : gms-profile.apks"
  VERBATIM)
list(APPEND outputs ${AA_SAMPLES_DIR}/gms-profile.apks)

# Malformed archives derived from basic-activity.apk (robustness tests).
foreach(kind truncated bad-crc traversal duplicate bomb bad-manifest bad-dex)
  set(out ${AA_SAMPLES_DIR}/malformed-${kind}.apk)
  add_custom_command(OUTPUT ${out}
    COMMAND apkgen corrupt ${kind} ${AA_SAMPLES_DIR}/basic-activity.apk -o ${out}
    DEPENDS apkgen ${AA_SAMPLES_DIR}/basic-activity.apk
    COMMENT "apkgen : malformed-${kind}.apk"
    VERBATIM)
  list(APPEND outputs ${out})
endforeach()

add_custom_target(samples ALL DEPENDS ${outputs})
