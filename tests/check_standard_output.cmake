# cmake -DROOT=<dépôt> -P check_standard_output.cmake
#
# stdout and stderr are shared by the processes of the device: the runtime writes them through
# aa::log::write_standard or print_error (one system write per line; runtime/common/log.h), never
# with std::fprintf or std::fwrite, whose pieces another process's line may separate.
file(GLOB_RECURSE sources ${ROOT}/runtime/*.cpp ${ROOT}/runtime/*.h ${ROOT}/apps/*.cpp)
list(FILTER sources EXCLUDE REGEX "/third_party/")
set(found "")
foreach(source IN LISTS sources)
  file(STRINGS "${source}" lines REGEX "(fprintf|vfprintf)[(](stderr|stdout)|(fwrite|fputs|fputc)[(].*, *(stderr|stdout)[)]|std::cerr <<")
  foreach(line IN LISTS lines)
    string(STRIP "${line}" line)
    if(line MATCHES "^//")
      continue()
    endif()
    file(RELATIVE_PATH name ${ROOT} "${source}")
    string(APPEND found "\n  ${name} : ${line}")
  endforeach()
endforeach()
if(found)
  message(FATAL_ERROR "écritures directes sur une sortie standard (voir runtime/common/log.h) :${found}")
endif()
list(LENGTH sources count)
if(count LESS 200)
  message(FATAL_ERROR "seulement ${count} fichiers lus dans ${ROOT}")
endif()
message(STATUS "sorties standard : ${count} fichiers sans écriture directe")
