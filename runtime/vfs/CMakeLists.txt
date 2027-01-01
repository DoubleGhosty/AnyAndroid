add_library(aa_vfs STATIC host_threads.cpp inotify.cpp procfs.cpp vfs.cpp)
target_link_libraries(aa_vfs PUBLIC aa_image)
