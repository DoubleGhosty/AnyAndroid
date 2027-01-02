cmake_minimum_required(VERSION 3.21)

project(AnyAndroid
  VERSION 0.1.0
  DESCRIPTION "Runtime de compatibilité Android pour Windows (prototype de recherche)"
  LANGUAGES C CXX)

if(NOT WIN32)
  message(WARNING "AnyAndroid cible Windows : le backend Win32 et la CLI ne seront pas construits.")
endif()

set(CMAKE_CXX_STANDARD 20)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_EXTENSIONS OFF)
set(CMAKE_EXPORT_COMPILE_COMMANDS ON)

if(NOT CMAKE_BUILD_TYPE AND NOT CMAKE_CONFIGURATION_TYPES)
  set(CMAKE_BUILD_TYPE RelWithDebInfo CACHE STRING "Type de build" FORCE)
endif()

option(AA_WARNINGS_AS_ERRORS "Traiter les avertissements comme des erreurs" OFF)
option(AA_BUILD_TESTS "Construire les tests" ON)
option(AA_BUILD_SAMPLES "Construire les APK de démonstration" ON)
option(AA_NETWORK_TESTS "Tests e2e sur le vrai réseau (Internet et serveurs de Google)" OFF)
option(AA_ARM64 "Bibliothèques natives ARM64 par traduction (dynarmic, ADR-013)" OFF)

# Options communes à toutes les cibles du projet.
add_library(aa_compile_options INTERFACE)
target_compile_definitions(aa_compile_options INTERFACE
  NOMINMAX WIN32_LEAN_AND_MEAN UNICODE _UNICODE _WIN32_WINNT=0x0A00
  AA_VERSION="${PROJECT_VERSION}")
if(MSVC)
  target_compile_options(aa_compile_options INTERFACE /W4 /utf-8 /permissive- /EHsc)
  if(AA_WARNINGS_AS_ERRORS)
    target_compile_options(aa_compile_options INTERFACE /WX)
  endif()
else()
  target_compile_options(aa_compile_options INTERFACE
    -Wall -Wextra -Wpedantic -Wshadow -Wno-unused-parameter -Wno-missing-field-initializers)
  if(AA_WARNINGS_AS_ERRORS)
    target_compile_options(aa_compile_options INTERFACE -Werror)
  endif()
endif()

# Exécutables autonomes : pas de dépendance aux DLL du runtime MinGW, et une
# pile plus grande pour l'interpréteur (un appel Java = un appel C++).
if(MINGW)
  add_link_options(-static -static-libgcc -static-libstdc++ -Wl,--stack,16777216)
elseif(MSVC)
  add_link_options(/STACK:16777216)
endif()

set(AA_RUNTIME_DIR ${PROJECT_SOURCE_DIR}/runtime)

add_subdirectory(runtime/common)
add_subdirectory(runtime/regex)
add_subdirectory(runtime/apk-inspector)
add_subdirectory(runtime/image)
add_subdirectory(runtime/vfs)
add_subdirectory(runtime/resources)
add_subdirectory(runtime/dex-engine)
add_subdirectory(runtime/elf)
add_subdirectory(runtime/bionic)
if(AA_ARM64)
  # dynarmic (0BSD) and its bundled dependencies; the headers of Boost it includes (icl, variant)
  # are in runtime/third_party/boost.
  set(DYNARMIC_FRONTENDS A64 CACHE STRING "" FORCE)
  set(DYNARMIC_TESTS OFF CACHE BOOL "" FORCE)
  set(DYNARMIC_USE_BUNDLED_EXTERNALS ON CACHE BOOL "" FORCE)
  set(DYNARMIC_WARNINGS_AS_ERRORS OFF CACHE BOOL "" FORCE)
  set(DYNARMIC_USE_PRECOMPILED_HEADERS OFF CACHE BOOL "" FORCE)
  set(Boost_INCLUDE_DIR ${PROJECT_SOURCE_DIR}/runtime/third_party/boost/include CACHE PATH "" FORCE)
  set(BOOST_ROOT ${PROJECT_SOURCE_DIR}/runtime/third_party/boost CACHE PATH "" FORCE)
  add_subdirectory(runtime/third_party/dynarmic EXCLUDE_FROM_ALL)
  add_subdirectory(runtime/arm64)
endif()
add_subdirectory(runtime/third_party/miniz)
add_subdirectory(runtime/third_party/freetype)
add_subdirectory(runtime/third_party/harfbuzz)
add_subdirectory(runtime/third_party/libwebp)
add_subdirectory(runtime/third_party/wuffs)
add_subdirectory(runtime/third_party/skia)
add_subdirectory(runtime/third_party/sqlite)
add_subdirectory(runtime/third_party/expat)
add_subdirectory(runtime/third_party/bionic-dns)
add_subdirectory(runtime/third_party/tremolo)
add_subdirectory(runtime/third_party/mp3dec)
add_subdirectory(runtime/third_party/libopus)
add_subdirectory(runtime/third_party/libvpx)
add_subdirectory(runtime/third_party/libdav1d)
add_subdirectory(runtime/third_party/libhevc)
add_subdirectory(runtime/third_party/libm4vh263)
add_subdirectory(runtime/third_party/opencore-amr)
add_subdirectory(runtime/third_party/boringssl)
add_subdirectory(runtime/third_party/conscrypt)
add_subdirectory(runtime/text)
add_subdirectory(runtime/webview)
add_subdirectory(runtime/framework-bridge)
add_subdirectory(runtime/lifecycle)
add_subdirectory(runtime/compat)
add_subdirectory(backends)
add_subdirectory(tools/apkgen)
if(WIN32)
  add_subdirectory(apps/cli)
endif()

# Host code in Java (ADR-006), built only with a JDK >= 17 and R8's jar.
set(AA_R8_JAR "" CACHE FILEPATH "r8.jar (D8) pour compiler le code d'hôte Java (ADR-006)")
find_package(Java 17 COMPONENTS Development Runtime QUIET)
if(WIN32 AND Java_JAVAC_EXECUTABLE AND AA_R8_JAR AND EXISTS "${AA_R8_JAR}")
  set(AA_ANDROID_HOST ON)
  add_subdirectory(runtime/android-host)
  include(apps/host_app.cmake)
  aa_host_app(speech)
  aa_host_app(print)
  aa_host_app(recognition)
  aa_host_app(credential)
  message(STATUS "Code d'hôte Java : javac ${Java_VERSION_STRING}, ${AA_R8_JAR}")
else()
  set(AA_ANDROID_HOST OFF)
endif()

if(AA_BUILD_SAMPLES)
  add_subdirectory(samples)
endif()

if(AA_BUILD_TESTS)
  enable_testing()
  add_subdirectory(tests)
endif()

find_package(Python3 COMPONENTS Interpreter QUIET)
if(Python3_Interpreter_FOUND)
  add_custom_target(progress
    COMMAND ${Python3_EXECUTABLE} ${CMAKE_CURRENT_SOURCE_DIR}/tools/progress.py
    WORKING_DIRECTORY ${CMAKE_CURRENT_SOURCE_DIR}
    COMMENT "Génération des visualisations de progression AnyAndroid (dashboard HTML, Treemap SVG, JSON)"
  )
endif()
