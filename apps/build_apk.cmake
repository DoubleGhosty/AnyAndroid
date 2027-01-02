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
# R.java, from the numbers apkgen gives the resources.
run("${APKGEN}" build --manifest "${DIR}/AndroidManifest.xml" --res "${DIR}/res" --r-txt "${WORK}/R.txt" -o "${WORK}/resources.apk")
file(READ "${DIR}/AndroidManifest.xml" manifest)
string(REGEX MATCH "package=\"([^\"]+)\"" package "${manifest}")
set(r_java "package ${CMAKE_MATCH_1};\n\nfinal class R {\n")
file(STRINGS "${WORK}/R.txt" ids REGEX "^int [a-z]+ [A-Za-z0-9_]+ 0x")
set(type "")
foreach(id IN LISTS ids)
  string(REGEX MATCH "^int ([a-z]+) ([A-Za-z0-9_]+) (0x[0-9a-f]+)" id "${id}")
  if(NOT CMAKE_MATCH_1 STREQUAL type)
    if(type)
      string(APPEND r_java "  }\n")
    endif()
    set(type "${CMAKE_MATCH_1}")
    string(APPEND r_java "  static final class ${type} {\n")
  endif()
  string(APPEND r_java "    static final int ${CMAKE_MATCH_2} = ${CMAKE_MATCH_3};\n")
endforeach()
file(WRITE "${WORK}/R.java" "${r_java}  }\n}\n")

file(WRITE "${WORK}/classpath.args" "-cp\n\"${HOST}/stubs${sep}${HOST}/classes\"\n")
run("${JAVAC}" --release 17 -encoding UTF-8 -Xlint:-options -nowarn "@${WORK}/classpath.args" -d "${WORK}/classes" "${WORK}/R.java" ${SOURCES})
file(GLOB_RECURSE classes "${WORK}/classes/*.class")
execute_process(COMMAND ${CMAKE_COMMAND} -E tar cf "${WORK}/host.jar" --format=zip .
  WORKING_DIRECTORY "${HOST}/classes" COMMAND_ERROR_IS_FATAL ANY)
run("${JAVA}" -cp "${R8}" com.android.tools.r8.D8 --release --min-api 33 --classpath "${HOST}/stubs.jar"
    --classpath "${WORK}/host.jar" --output "${WORK}/dex" ${classes})
run("${APKGEN}" build --manifest "${DIR}/AndroidManifest.xml" --res "${DIR}/res" --asset "${WORK}/dex/classes.dex=classes.dex"
    -o "${OUT}")
