# javac, D8 then apkgen; see host_app.cmake. HOST: the classes that runtime/android-host/build_host_dex.cmake left, only
# compiled against.
file(REMOVE_RECURSE "${WORK}")
file(MAKE_DIRECTORY "${WORK}/classes" "${WORK}/dex")

function(run)
  execute_process(COMMAND ${ARGN} RESULT_VARIABLE code OUTPUT_VARIABLE out ERROR_VARIABLE err)
  if(NOT code EQUAL 0)
    message(FATAL_ERROR "échec (${code}) : ${ARGN}\n${out}\n${err}")
  endif()
endfunction()

if(CMAKE_HOST_WIN32)
  set(sep ";")
else()
  set(sep ":")
endif()
file(WRITE "${WORK}/classpath.args" "-cp\n\"${HOST}/stubs${sep}${HOST}/classes\"\n")
run("${JAVAC}" --release 17 -encoding UTF-8 -Xlint:-options -nowarn "@${WORK}/classpath.args" -d "${WORK}/classes" ${SOURCES})
file(GLOB_RECURSE classes "${WORK}/classes/*.class")
execute_process(COMMAND ${CMAKE_COMMAND} -E tar cf "${WORK}/host.jar" --format=zip .
  WORKING_DIRECTORY "${HOST}/classes" COMMAND_ERROR_IS_FATAL ANY)
run("${JAVA}" -cp "${R8}" com.android.tools.r8.D8 --release --min-api 33 --classpath "${HOST}/stubs.jar"
    --classpath "${WORK}/host.jar" --output "${WORK}/dex" ${classes})
run("${APKGEN}" build --manifest "${DIR}/AndroidManifest.xml" --res "${DIR}/res" --asset "${WORK}/dex/classes.dex=classes.dex"
    -o "${OUT}")
