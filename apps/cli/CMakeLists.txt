enable_language(RC)

add_executable(anyandroid main.cpp anyandroid.rc)
target_link_libraries(anyandroid PRIVATE
  aa_compat aa_lifecycle aa_image aa_vfs aa_res aa_backend_headless aa_backend_win32 aa_miniz aa_elf aa_bionic)
if(AA_ARM64)
  target_compile_definitions(anyandroid PRIVATE AA_HAVE_ARM64)  # lib/arm64-v8a by translation (ADR-013)
  target_link_libraries(anyandroid PRIVATE aa_arm64)  # elf-exec: AArch64 executables
endif()
if(MINGW)
  target_link_options(anyandroid PRIVATE -municode)
endif()
