# Runs one command and checks its exit code and standard output.
#
#   cmake -DCMD=<exe|arg|arg...> -DEXPECT_CODE=<n>
#         [-DGOLDEN=<fichier> [-DUNORDERED=<regex>]] [-DMATCH=<regex>] [-DERROR_MATCH=<regex>]
#         [-DREJECT=<regex>]
#         [-DACTUAL=<fichier>]
#         [-DFRESH_DIR=<dossier> [-DKEEP_DATA=1]] [-DFRAME=<fichier.png> -DFRAME_SIZE=<l>x<h>
#         [-DFRAME_PROBES=<x>,<y>,#RRGGBB|... -DPROBE_CLI=<exe|arg...>]]
#         -P run_check.cmake
#
# Arguments are separated by '|' so that they survive CTest's list handling.
# FRESH_DIR (the --data-dir of the command) is emptied before the run, unless
# KEEP_DATA is set (a second run on what a previous test left). FRAME
# (the --frame-out of the command) must be a PNG of FRAME_SIZE afterwards,
# whose pixels have the colours of FRAME_PROBES (read by `image probe`).
# REJECT must not be found in the standard output (an application that crashes in the background
# of the one under test, for instance). ERROR_MATCH is looked for in the standard error, where the application's
# log (logcat format) goes. The lines of GOLDEN that UNORDERED finds must be in the output, in
# their order, but anywhere among the others: those of another process, whose moment is its own.

string(REPLACE "|" ";" command "${CMD}")
# No test opens the host's microphone: a device without one, unless the test makes one up (audio_capture.h).
if(NOT DEFINED ENV{AA_HOST_MICROPHONE})
  set(ENV{AA_HOST_MICROPHONE} none)
endif()
# Nor does any read the PC's position: no location service, unless the test makes one up (host_location.h).
if(NOT DEFINED ENV{AA_HOST_LOCATION})
  set(ENV{AA_HOST_LOCATION} none)
endif()
# Nor does any open or look for the webcam: no camera, unless the test makes one up (host_camera.h).
if(NOT DEFINED ENV{AA_HOST_CAMERA})
  set(ENV{AA_HOST_CAMERA} none)
endif()
# Nor does any read its sensors: none, unless the test makes some up (host_sensors.h).
if(NOT DEFINED ENV{AA_HOST_SENSORS})
  set(ENV{AA_HOST_SENSORS} none)
endif()
# Nor does any use its voices: none, unless the test makes some up (host_voices.h).
if(NOT DEFINED ENV{AA_HOST_VOICES})
  set(ENV{AA_HOST_VOICES} none)
endif()
# Nor does any use its printers: none, unless the test makes some up (host_printers.h).
if(NOT DEFINED ENV{AA_HOST_PRINTERS})
  set(ENV{AA_HOST_PRINTERS} none)
endif()
# Nor its recognizers (host_recognizers.h).
if(NOT DEFINED ENV{AA_HOST_RECOGNIZERS})
  set(ENV{AA_HOST_RECOGNIZERS} none)
endif()
# Nor asks its owner anything by Windows Hello (host_hello.h).
if(NOT DEFINED ENV{AA_HOST_HELLO})
  set(ENV{AA_HOST_HELLO} none)
endif()
# Programs on AOSP's real libcore (FRESH_DIR set) load the framework from the
# system image: allow them more time, especially under a parallel ctest.
if(DEFINED FRESH_DIR)
  set(timeout 300)
else()
  set(timeout 60)
endif()

if(DEFINED FRESH_DIR AND NOT KEEP_DATA)
  file(REMOVE_RECURSE "${FRESH_DIR}")
  file(MAKE_DIRECTORY "${FRESH_DIR}")
endif()
if(DEFINED FRAME)
  file(REMOVE "${FRAME}")
endif()
# anyandroid always writes UTF-8: decode it as such, whatever the code page
# of the console running CTest.
execute_process(COMMAND ${command}
  RESULT_VARIABLE code
  OUTPUT_VARIABLE out
  ERROR_VARIABLE err
  ENCODING UTF8
  TIMEOUT ${timeout})
string(REPLACE "\r\n" "\n" out "${out}")
string(REPLACE "\r\n" "\n" err "${err}")

if(DEFINED ACTUAL)
  file(WRITE "${ACTUAL}" "${out}")
endif()

# CODE ANY: the test checks the output only (an application whose own background work may end
# the process, as GmsCore's crash handler does, independently of what is tested).
if(NOT "${EXPECT_CODE}" STREQUAL "ANY" AND NOT "${code}" STREQUAL "${EXPECT_CODE}")
  message(FATAL_ERROR "code de sortie ${code} (attendu ${EXPECT_CODE})\n--- stdout ---\n${out}\n--- stderr ---\n${err}")
endif()

if(DEFINED GOLDEN)
  file(READ "${GOLDEN}" expected)
  string(REPLACE "\r\n" "\n" expected "${expected}")
  set(actual "${out}")
  if(DEFINED UNORDERED)
    set(line "[^\n]*${UNORDERED}[^\n]*\n")
    string(REGEX MATCHALL "${line}" elsewhere "${expected}")
    string(REGEX MATCHALL "${line}" found "${actual}")
    if("${elsewhere}" STREQUAL "" OR NOT "${found}" STREQUAL "${elsewhere}")
      message(FATAL_ERROR "lignes « ${UNORDERED} » différentes de ${GOLDEN}\n--- attendues ---\n${elsewhere}\n--- obtenue ---\n${out}\n--- stderr ---\n${err}")
    endif()
    string(REGEX REPLACE "${line}" "" expected "${expected}")
    string(REGEX REPLACE "${line}" "" actual "${actual}")
  endif()
  if(DEFINED IGNORE)
    string(REGEX REPLACE "[^\n]*${IGNORE}[^\n]*\n" "" expected "${expected}")
    string(REGEX REPLACE "[^\n]*${IGNORE}[^\n]*\n" "" actual "${actual}")
  endif()
  if(NOT "${actual}" STREQUAL "${expected}")
    message(FATAL_ERROR "sortie différente de ${GOLDEN}\n--- obtenue ---\n${out}\n--- stderr ---\n${err}")
  endif()
endif()

if(DEFINED MATCH AND NOT "${out}" MATCHES "${MATCH}")
  message(FATAL_ERROR "la sortie ne contient pas « ${MATCH} »\n--- stdout ---\n${out}\n--- stderr ---\n${err}")
endif()

if(DEFINED REJECT AND "${out}" MATCHES "[^\n]*${REJECT}[^\n]*")
  message(FATAL_ERROR "la sortie contient « ${CMAKE_MATCH_0} »\n--- stdout ---\n${out}\n--- stderr ---\n${err}")
endif()

if(DEFINED ERROR_MATCH AND NOT "${err}" MATCHES "${ERROR_MATCH}")
  message(FATAL_ERROR "la sortie d'erreur ne contient pas « ${ERROR_MATCH} »\n--- stderr ---\n${err}")
endif()

if(DEFINED FRAME)
  if(NOT EXISTS "${FRAME}")
    message(FATAL_ERROR "aucune image écrite dans ${FRAME}\n--- stderr ---\n${err}")
  endif()
  # PNG signature, then the IHDR chunk: width and height, big-endian.
  file(READ "${FRAME}" head LIMIT 24 HEX)
  string(SUBSTRING "${head}" 0 16 signature)
  string(SUBSTRING "${head}" 32 8 width_hex)
  string(SUBSTRING "${head}" 40 8 height_hex)
  math(EXPR width "0x${width_hex}")
  math(EXPR height "0x${height_hex}")
  if(NOT signature STREQUAL "89504e470d0a1a0a" OR NOT "${width}x${height}" STREQUAL "${FRAME_SIZE}")
    message(FATAL_ERROR "${FRAME} : PNG ${width}x${height} (attendu ${FRAME_SIZE}), signature ${signature}")
  endif()
  if(DEFINED FRAME_PROBES)
    string(REPLACE "|" ";" probes "${FRAME_PROBES}")
    string(REPLACE "|" ";" probe_cli "${PROBE_CLI}")
    set(points "")
    set(expected "")
    foreach(probe IN LISTS probes)
      string(REGEX MATCH "^([0-9]+,[0-9]+),(#[0-9A-F]+)$" valid "${probe}")
      if(NOT valid)
        message(FATAL_ERROR "sonde invalide « ${probe} » (attendu <x>,<y>,#RRGGBB)")
      endif()
      list(APPEND points "${CMAKE_MATCH_1}")
      string(APPEND expected "${probe}\n")
    endforeach()
    execute_process(COMMAND ${probe_cli} image probe "${FRAME}" ${points}
      RESULT_VARIABLE code
      OUTPUT_VARIABLE colors
      ERROR_VARIABLE err
      TIMEOUT 60)
    string(REPLACE "\r\n" "\n" colors "${colors}")
    if(NOT "${code}" STREQUAL "0" OR NOT "${colors}" STREQUAL "${expected}")
      message(FATAL_ERROR "${FRAME} : pixels différents des sondes (code ${code})\n--- attendus ---\n${expected}"
                          "--- obtenus ---\n${colors}\n--- stderr ---\n${err}")
    endif()
  endif()
endif()
