add_library(aa_vfs STATIC
  cpu_info.cpp
  host_threads.cpp
  inotify.cpp
  memory_map.cpp
  procfs.cpp
  vfs.cpp)
target_link_libraries(aa_vfs PUBLIC aa_image)
target_link_libraries(aa_vfs PRIVATE powrprof)
