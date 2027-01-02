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
  set(smali_args "")
  if(smali)  # none: an application without Java code
    set(smali_args --smali ${dir}/smali)
  endif()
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
    COMMAND apkgen build --manifest ${dir}/AndroidManifest.xml ${smali_args} ${res_args} ${asset_args} ${S_EXTRA_ARGS} -o ${out}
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
aa_sample(speech-demo)
aa_sample(recognition-demo)
aa_sample(hello-demo)
aa_sample(installer-demo)
aa_sample(share-demo)
aa_sample(share-target)
aa_sample(leaving-demo)
aa_sample(basic-activity)
aa_sample(two-screens)
aa_sample(dialog-demo)
aa_sample(broadcast-demo)
aa_sample(bind-demo)
aa_sample(accounts-demo)
aa_sample(fcm-demo)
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
aa_sample(location-demo)
aa_sample(camera-demo)
aa_sample(webkit-demo)
# A native library of a sample, <name>.so for lib/<abi>, built by clang and lld for
# <arch>-linux-android26 without the NDK, against empty stand-ins of the platform libraries it names
# (LIBS) so that its DT_NEEDED has them. Built as the NDK builds: -fstack-protector-strong (bionic's
# guard at %fs:0x28, G4-J8), and ELF TLS for __thread (-fno-emulated-tls, as from API 29:
# __tls_get_addr). OUT is given its path.
find_program(AA_CLANG clang REQUIRED)
set(AA_ABI_x86_64 x86_64)
set(AA_ABI_arm64-v8a aarch64)
function(aa_native_library name)
  cmake_parse_arguments(N "" "OUT;ABI;SOURCE" "LIBS" ${ARGN})
  set(dir ${CMAKE_CURRENT_BINARY_DIR}/native/${N_ABI})
  set(empty ${CMAKE_CURRENT_SOURCE_DIR}/native-lib/jni/empty.c)
  set(flags --target=${AA_ABI_${N_ABI}}-linux-android26 -fPIC -O2 -nostdlib -shared -fuse-ld=lld
      -Wl,-z,max-page-size=16384 -fstack-protector-strong -fno-emulated-tls)
  if(N_ABI STREQUAL "arm64-v8a")  # the atomic operations in place: theirs are in the NDK's compiler-rt
    list(APPEND flags -mno-outline-atomics)
  endif()
  set(stubs)
  foreach(lib ${N_LIBS})
    set(stub ${dir}/${name}-system/lib${lib}.so)
    add_custom_command(OUTPUT ${stub}
      COMMAND ${CMAKE_COMMAND} -E make_directory ${dir}/${name}-system
      COMMAND ${AA_CLANG} ${flags} -Wl,-soname,lib${lib}.so ${empty} -o ${stub}
      DEPENDS ${empty}
      COMMENT "clang : lib${lib}.so ${N_ABI} (vide, pour ${name})"
      VERBATIM)
    list(APPEND stubs ${stub})
  endforeach()
  set(so ${dir}/${name}.so)
  set(source ${CMAKE_CURRENT_SOURCE_DIR}/${N_SOURCE})
  add_custom_command(OUTPUT ${so}
    COMMAND ${AA_CLANG} ${flags} -Wl,-soname,${name}.so -Wl,--no-as-needed ${source} ${stubs} -o ${so}
    DEPENDS ${source} ${stubs}
    COMMENT "clang : ${name}.so ${N_ABI}"
    VERBATIM)
  set(${N_OUT} ${so} PARENT_SCOPE)
endfunction()

# native-lib: a real lib/x86_64/libnative.so (jni/native.c, G4); its arm64-v8a one stays a stub.
# native-lib-arm64: the same application with only lib/arm64-v8a/libnative.so, the same source run by
# translation (ADR-013, -DAA_ARM64=ON).
# gl-native: OpenGL ES, EGL and ANativeWindow from native threads (ADR-014, GL3), alike.
aa_native_library(libnative OUT native_so ABI x86_64 SOURCE native-lib/jni/native.c LIBS c log)
aa_sample(native-lib DEPENDS ${native_so} EXTRA_ARGS
  --stub-lib lib/arm64-v8a/libnative.so:aarch64
  --asset ${native_so}=lib/x86_64/libnative.so)
# split-demo: one application in three APKs, the activity of native-lib in the base.
file(GLOB_RECURSE native_lib_smali CONFIGURE_DEPENDS ${CMAKE_CURRENT_SOURCE_DIR}/native-lib/smali/*.smali)
aa_sample(split-demo DIR split-demo/base DEPENDS ${native_lib_smali}
  EXTRA_ARGS --smali ${CMAKE_CURRENT_SOURCE_DIR}/native-lib/smali)
aa_sample(split-demo-feature DIR split-demo/feature)
# update-demo: an application in two versions, and a part that is added to the second.
aa_sample(update-demo-v1 DIR update-demo/v1)
aa_sample(update-demo-v2 DIR update-demo/v2)
aa_sample(update-demo-module DIR update-demo/module)
aa_sample(split-demo-x86_64 DIR split-demo/config DEPENDS ${native_so} EXTRA_ARGS
  --asset ${native_so}=lib/x86_64/libnative.so)
set(gl_native SOURCE gl-native/jni/glnative.c LIBS c log android EGL GLESv2)
aa_native_library(libglnative OUT gl_so ABI x86_64 ${gl_native})
aa_sample(gl-native DEPENDS ${gl_so} EXTRA_ARGS --asset ${gl_so}=lib/x86_64/libglnative.so)
# native-activity: no Java code, the platform's android.app.NativeActivity (GL3).
set(activity_native SOURCE native-activity/jni/nativeactivity.c LIBS c log android EGL GLESv2)
aa_native_library(libnativeactivity OUT activity_so ABI x86_64 ${activity_native})
aa_sample(native-activity DEPENDS ${activity_so} EXTRA_ARGS
  --asset ${activity_so}=lib/x86_64/libnativeactivity.so)
# native-media: libmediandk from native code, the MP4 of the media tests in its assets.
set(clip ${CMAKE_SOURCE_DIR}/tests/e2e/data/media/testsrc2-sine440.mp4)
set(media_native SOURCE native-media/jni/nativemedia.c LIBS c log android mediandk)
aa_native_library(libnativemedia OUT media_so ABI x86_64 ${media_native})
set(media_clips ${clip})
set(media_assets --asset ${clip}=assets/clip.mp4)
foreach(f vp8.webm vp9.mp4 av1.mp4 hevc-b.mp4 mpeg4.mp4 h263.3gp)
  set(file ${CMAKE_SOURCE_DIR}/tests/e2e/data/media/testsrc2-${f})
  list(APPEND media_clips ${file})
  string(REPLACE "-b." "." f ${f})
  list(APPEND media_assets --asset ${file}=assets/${f})
endforeach()
aa_sample(native-media DEPENDS ${media_so} ${media_clips} EXTRA_ARGS
  --asset ${media_so}=lib/x86_64/libnativemedia.so ${media_assets})
# native-encode: the encoders of libmediandk from native code.
set(encode_native SOURCE native-encode/jni/nativeencode.c LIBS c log android mediandk)
aa_native_library(libnativeencode OUT encode_so ABI x86_64 ${encode_native})
aa_sample(native-encode DEPENDS ${encode_so} EXTRA_ARGS --asset ${encode_so}=lib/x86_64/libnativeencode.so)
# native-sound: a tone by libOpenSLES and by libaaudio from native code.
set(sound_native SOURCE native-sound/jni/nativesound.c LIBS c log android OpenSLES aaudio)
aa_native_library(libnativesound OUT sound_so ABI x86_64 ${sound_native})
aa_sample(native-sound DEPENDS ${sound_so} EXTRA_ARGS --asset ${sound_so}=lib/x86_64/libnativesound.so)
# native-record: the microphone by libaaudio and by libOpenSLES from native code.
set(record_native SOURCE native-record/jni/nativerecord.c LIBS c log android OpenSLES aaudio)
aa_native_library(libnativerecord OUT record_so ABI x86_64 ${record_native})
aa_sample(native-record DEPENDS ${record_so} EXTRA_ARGS --asset ${record_so}=lib/x86_64/libnativerecord.so)
# native-camera: the camera by libcamera2ndk and AImageReader from native code.
set(camera_native SOURCE native-camera/jni/nativecamera.c LIBS c log android camera2ndk mediandk)
aa_native_library(libnativecamera OUT camera_so ABI x86_64 ${camera_native})
aa_sample(native-camera DEPENDS ${camera_so} EXTRA_ARGS --asset ${camera_so}=lib/x86_64/libnativecamera.so)
# native-sensors: the sensors by ASensorManager from native code.
set(sensors_native SOURCE native-sensors/jni/nativesensors.c LIBS c log android)
aa_native_library(libnativesensors OUT sensors_so ABI x86_64 ${sensors_native})
aa_sample(native-sensors DEPENDS ${sensors_so} EXTRA_ARGS --asset ${sensors_so}=lib/x86_64/libnativesensors.so)
# native-images: AImageDecoder and AndroidBitmap_* (libjnigraphics) on the Bitmaps of an activity.
set(images_native SOURCE native-images/jni/nativeimages.c LIBS c log android jnigraphics)
aa_native_library(libnativeimages OUT images_so ABI x86_64 ${images_native})
aa_sample(native-images DEPENDS ${images_so} EXTRA_ARGS --asset ${images_so}=lib/x86_64/libnativeimages.so)
# native-system: the fonts and the services of libandroid, compared with what Java sees.
set(system_native SOURCE native-system/jni/nativesystem.c LIBS c dl log android icu nativehelper)
aa_native_library(libnativesystem OUT system_so ABI x86_64 ${system_native})
aa_sample(native-system DEPENDS ${system_so} EXTRA_ARGS --asset ${system_so}=lib/x86_64/libnativesystem.so)
# native-proc: /proc and /sys as native libraries read them.
set(proc_native SOURCE native-proc/jni/nativeproc.c LIBS c log)
aa_native_library(libnativeproc OUT proc_so ABI x86_64 ${proc_native})
aa_sample(native-proc DEPENDS ${proc_so} EXTRA_ARGS --asset ${proc_so}=lib/x86_64/libnativeproc.so)
# native-surface: a window made of layers, by ASurfaceControl and by SurfaceControl.
set(surface_native SOURCE native-surface/jni/nativesurface.c LIBS c log android nativewindow EGL GLESv2)
aa_native_library(libnativesurface OUT surface_so ABI x86_64 ${surface_native})
aa_sample(native-surface DEPENDS ${surface_so} EXTRA_ARGS --asset ${surface_so}=lib/x86_64/libnativesurface.so)
# native-video: a video in the window of a NativeActivity, by AMediaCodec.
set(quadrants ${CMAKE_SOURCE_DIR}/tests/e2e/data/media/quadrants-96x64.h264)
set(video_native SOURCE native-video/jni/nativevideo.c LIBS c log android mediandk)
aa_native_library(libnativevideo OUT video_so ABI x86_64 ${video_native})
aa_sample(native-video DEPENDS ${video_so} ${quadrants} EXTRA_ARGS
  --asset ${video_so}=lib/x86_64/libnativevideo.so --asset ${quadrants}=assets/clip.h264)
if(AA_ARM64)
  aa_native_library(libnative OUT native_arm_so ABI arm64-v8a SOURCE native-lib/jni/native.c LIBS c log)
  aa_sample(native-lib-arm64 DIR native-lib DEPENDS ${native_arm_so} EXTRA_ARGS
    --asset ${native_arm_so}=lib/arm64-v8a/libnative.so)
  aa_native_library(libglnative OUT gl_arm_so ABI arm64-v8a ${gl_native})
  aa_sample(gl-native-arm64 DIR gl-native DEPENDS ${gl_arm_so} EXTRA_ARGS
    --asset ${gl_arm_so}=lib/arm64-v8a/libglnative.so)
  aa_native_library(libnativeactivity OUT activity_arm_so ABI arm64-v8a ${activity_native})
  aa_sample(native-activity-arm64 DIR native-activity DEPENDS ${activity_arm_so} EXTRA_ARGS
    --asset ${activity_arm_so}=lib/arm64-v8a/libnativeactivity.so)
  aa_native_library(libnativemedia OUT media_arm_so ABI arm64-v8a ${media_native})
  aa_sample(native-media-arm64 DIR native-media DEPENDS ${media_arm_so} ${media_clips} EXTRA_ARGS
    --asset ${media_arm_so}=lib/arm64-v8a/libnativemedia.so ${media_assets})
  aa_native_library(libnativeencode OUT encode_arm_so ABI arm64-v8a ${encode_native})
  aa_sample(native-encode-arm64 DIR native-encode DEPENDS ${encode_arm_so} EXTRA_ARGS
    --asset ${encode_arm_so}=lib/arm64-v8a/libnativeencode.so)
  aa_native_library(libnativesound OUT sound_arm_so ABI arm64-v8a ${sound_native})
  aa_sample(native-sound-arm64 DIR native-sound DEPENDS ${sound_arm_so} EXTRA_ARGS
    --asset ${sound_arm_so}=lib/arm64-v8a/libnativesound.so)
  aa_native_library(libnativerecord OUT record_arm_so ABI arm64-v8a ${record_native})
  aa_sample(native-record-arm64 DIR native-record DEPENDS ${record_arm_so} EXTRA_ARGS
    --asset ${record_arm_so}=lib/arm64-v8a/libnativerecord.so)
  aa_native_library(libnativecamera OUT camera_arm_so ABI arm64-v8a ${camera_native})
  aa_sample(native-camera-arm64 DIR native-camera DEPENDS ${camera_arm_so} EXTRA_ARGS
    --asset ${camera_arm_so}=lib/arm64-v8a/libnativecamera.so)
  aa_native_library(libnativesensors OUT sensors_arm_so ABI arm64-v8a ${sensors_native})
  aa_sample(native-sensors-arm64 DIR native-sensors DEPENDS ${sensors_arm_so} EXTRA_ARGS
    --asset ${sensors_arm_so}=lib/arm64-v8a/libnativesensors.so)
  aa_native_library(libnativeimages OUT images_arm_so ABI arm64-v8a ${images_native})
  aa_sample(native-images-arm64 DIR native-images DEPENDS ${images_arm_so} EXTRA_ARGS
    --asset ${images_arm_so}=lib/arm64-v8a/libnativeimages.so)
  aa_native_library(libnativesystem OUT system_arm_so ABI arm64-v8a ${system_native})
  aa_sample(native-system-arm64 DIR native-system DEPENDS ${system_arm_so} EXTRA_ARGS
    --asset ${system_arm_so}=lib/arm64-v8a/libnativesystem.so)
  aa_native_library(libnativeproc OUT proc_arm_so ABI arm64-v8a ${proc_native})
  aa_sample(native-proc-arm64 DIR native-proc DEPENDS ${proc_arm_so} EXTRA_ARGS
    --asset ${proc_arm_so}=lib/arm64-v8a/libnativeproc.so)
  aa_native_library(libnativesurface OUT surface_arm_so ABI arm64-v8a ${surface_native})
  aa_sample(native-surface-arm64 DIR native-surface DEPENDS ${surface_arm_so} EXTRA_ARGS
    --asset ${surface_arm_so}=lib/arm64-v8a/libnativesurface.so)
  aa_native_library(libnativevideo OUT video_arm_so ABI arm64-v8a ${video_native})
  aa_sample(native-video-arm64 DIR native-video DEPENDS ${video_arm_so} ${quadrants} EXTRA_ARGS
    --asset ${video_arm_so}=lib/arm64-v8a/libnativevideo.so --asset ${quadrants}=assets/clip.h264)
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

# signed-demo: three versions of an application signed (scheme v1, by the JDK's jarsigner) by one
# signer, the third by another one too, and altered after it was signed. The keys are made by the
# build: they sign nothing else.
if(AA_ANDROID_HOST)
  get_filename_component(jdk ${Java_JAVAC_EXECUTABLE} DIRECTORY)
  foreach(signer one two)
    set(key_${signer} ${CMAKE_CURRENT_BINARY_DIR}/signer-${signer}.p12)
    add_custom_command(OUTPUT ${key_${signer}}
      COMMAND ${jdk}/keytool -genkeypair -keystore ${key_${signer}} -storetype PKCS12 -storepass anyandroid
              -alias ${signer} -dname CN=${signer} -keyalg RSA -keysize 2048 -validity 36500
      COMMENT "keytool : signer-${signer}.p12"
      VERBATIM)
  endforeach()
  foreach(v 1 2 3)
    aa_sample(signed-demo-v${v}-unsigned DIR signed-demo/v${v})
  endforeach()
  function(aa_signed name version signer)
    set(out ${AA_SAMPLES_DIR}/${name}.apk)
    add_custom_command(OUTPUT ${out}
      COMMAND ${jdk}/jarsigner -keystore ${key_${signer}} -storepass anyandroid -sigalg SHA256withRSA -digestalg SHA-256
              -signedjar ${out} ${AA_SAMPLES_DIR}/signed-demo-v${version}-unsigned.apk ${signer}
      ${ARGN}
      DEPENDS ${key_${signer}} ${AA_SAMPLES_DIR}/signed-demo-v${version}-unsigned.apk
              ${CMAKE_CURRENT_SOURCE_DIR}/signed-demo/altered/assets/note.txt
      COMMENT "jarsigner : ${name}.apk"
      VERBATIM)
    set(outputs ${outputs} ${out} PARENT_SCOPE)
  endfunction()
  foreach(v 1 2 3)
    aa_signed(signed-demo-v${v} ${v} one)
  endforeach()
  aa_signed(signed-demo-other 3 two)
  aa_signed(signed-demo-altered 3 one COMMAND ${Java_JAR_EXECUTABLE} --update --file ${AA_SAMPLES_DIR}/signed-demo-altered.apk
            -C ${CMAKE_CURRENT_SOURCE_DIR}/signed-demo/altered assets/note.txt)
  # shared-demo: packages of one identity (android:sharedUserId), updates of one that lose it, leave it
  # (sharedUserMaxSdkVersion) or come back, one that left it before, and one of another signer that claims it.
  file(GLOB_RECURSE shared_smali CONFIGURE_DEPENDS ${CMAKE_CURRENT_SOURCE_DIR}/shared-demo/smali/*.smali)
  foreach(each one:one two:one two-left:one two-leaving:one two-back:one impostor:two apart:two)
    string(REPLACE ":" ";" each ${each})
    list(GET each 0 name)
    list(GET each 1 signer)
    aa_sample(shared-demo-${name}-unsigned DIR shared-demo/${name} DEPENDS ${shared_smali}
              EXTRA_ARGS --smali ${CMAKE_CURRENT_SOURCE_DIR}/shared-demo/smali)
    set(out ${AA_SAMPLES_DIR}/shared-demo-${name}.apk)
    add_custom_command(OUTPUT ${out}
      COMMAND ${jdk}/jarsigner -keystore ${key_${signer}} -storepass anyandroid -sigalg SHA256withRSA -digestalg SHA-256
              -signedjar ${out} ${AA_SAMPLES_DIR}/shared-demo-${name}-unsigned.apk ${signer}
      DEPENDS ${key_${signer}} ${AA_SAMPLES_DIR}/shared-demo-${name}-unsigned.apk
      COMMENT "jarsigner : shared-demo-${name}.apk"
      VERBATIM)
    list(APPEND outputs ${out})
  endforeach()
endif()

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
