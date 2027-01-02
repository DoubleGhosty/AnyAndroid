# The speech engine of the device: an Android application in Java, compiled against the declarations of
# runtime/android-host/stubs and the host code (aa.host.HostVoices), and placed beside the host's DEX.
set(dir ${CMAKE_CURRENT_SOURCE_DIR})
file(GLOB sources CONFIGURE_DEPENDS ${dir}/java/com/anyandroid/tts/*.java)
file(GLOB_RECURSE resources CONFIGURE_DEPENDS ${dir}/res/*.xml)
set(out ${CMAKE_BINARY_DIR}/apps/cli/anyandroid-speech.apk)
add_custom_command(OUTPUT ${out}
  COMMAND ${CMAKE_COMMAND}
    -DJAVAC=${Java_JAVAC_EXECUTABLE} -DJAVA=${Java_JAVA_EXECUTABLE} -DR8=${AA_R8_JAR} -DAPKGEN=$<TARGET_FILE:apkgen>
    "-DSOURCES=${sources}" -DDIR=${dir} -DHOST=${CMAKE_BINARY_DIR}/runtime/android-host/work
    -DWORK=${CMAKE_CURRENT_BINARY_DIR}/work -DOUT=${out}
    -P ${dir}/build_apk.cmake
  DEPENDS apkgen ${AA_HOST_DEX} ${sources} ${resources} ${dir}/AndroidManifest.xml ${dir}/build_apk.cmake
  COMMENT "javac + D8 + apkgen : anyandroid-speech.apk"
  VERBATIM)
add_custom_target(anyandroid_speech ALL DEPENDS ${out})
add_dependencies(anyandroid_speech anyandroid_host_dex)
