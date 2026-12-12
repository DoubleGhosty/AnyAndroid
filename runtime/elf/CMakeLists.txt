add_library(aa_elf STATIC elf_loader.cpp elf_tls.cpp)
target_link_libraries(aa_elf PUBLIC aa_common)
