# AArch64 code by translation (ADR-013), with dynarmic (runtime/third_party/dynarmic). Built with
# -DAA_ARM64=ON only.
enable_language(ASM)
add_library(aa_arm64 STATIC arm64.cpp guest_abi.cpp signal_frame.cpp host_call.S memory.S)
target_include_directories(aa_arm64 PUBLIC ${PROJECT_SOURCE_DIR}/runtime)
target_link_libraries(aa_arm64 PUBLIC aa_elf PRIVATE aa_bionic aa_compile_options dynarmic)
