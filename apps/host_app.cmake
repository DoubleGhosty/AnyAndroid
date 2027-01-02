# The system applications that come with the host instead of the system image: Android applications in Java, in apps/<name>,
# compiled against the declarations of runtime/android-host/stubs and the host code (aa.host), and placed beside the host's DEX
# as anyandroid-<name>.apk. Each is also in kHostApps (apps/cli/main.cpp) and HostApps.java, which put it on the device.
function(aa_host_app name)
  set(dir ${CMAKE_SOURCE_DIR}/apps/${name})
  file(GLOB_RECURSE sources CONFIGURE_DEPENDS ${dir}/java/*.java)
  file(GLOB_RECURSE resources CONFIGURE_DEPENDS ${dir}/res/*.xml)
  set(script ${CMAKE_SOURCE_DIR}/apps/build_apk.cmake)
  set(out ${CMAKE_BINARY_DIR}/apps/cli/anyandroid-${name}.apk)
  add_custom_command(OUTPUT ${out}
    COMMAND ${CMAKE_COMMAND}
      -DJAVAC=${Java_JAVAC_EXECUTABLE} -DJAVA=${Java_JAVA_EXECUTABLE} -DR8=${AA_R8_JAR} -DAPKGEN=$<TARGET_FILE:apkgen>
      "-DSOURCES=${sources}" -DDIR=${dir} -DHOST=${CMAKE_BINARY_DIR}/runtime/android-host/work
      -DWORK=${CMAKE_BINARY_DIR}/apps/${name}/work -DOUT=${out}
      -P ${script}
    DEPENDS apkgen ${AA_HOST_DEX} ${sources} ${resources} ${dir}/AndroidManifest.xml ${script}
    COMMENT "javac + D8 + apkgen : anyandroid-${name}.apk"
    VERBATIM)
  add_custom_target(anyandroid_${name} ALL DEPENDS ${out})
  add_dependencies(anyandroid_${name} anyandroid_host_dex)
endfunction()
