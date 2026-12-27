add_library(aa_vfs STATIC inotify.cpp procfs.cpp vfs.cpp)
target_link_libraries(aa_vfs PUBLIC aa_image)
