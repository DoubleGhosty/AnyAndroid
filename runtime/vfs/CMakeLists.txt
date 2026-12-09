add_library(aa_vfs STATIC inotify.cpp vfs.cpp)
target_link_libraries(aa_vfs PUBLIC aa_image)
