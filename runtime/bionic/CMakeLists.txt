# The bionic shims (G4-J5, ADR-009): libc, libm, libdl and liblog for Android x86_64 shared
# objects loaded by runtime/elf.
enable_language(ASM)  # setjmp.S
add_library(aa_bionic STATIC
  barriers.cpp
  calendar.cpp
  cfi.cpp
  children.cpp
  choreographer.cpp
  core.cpp
  directories.cpp
  dl.cpp
  error_text.cpp
  file_tree.cpp
  files.cpp
  format.cpp
  glob.cpp
  iconv.cpp
  jnigraphics.cpp
  kernel.cpp
  setjmp.S
  locale.cpp
  log.cpp
  looper.cpp
  math.cpp
  math_long.cpp
  multinetwork.cpp
  net.cpp
  netdb.cpp
  options.cpp
  paths.cpp
  performance.cpp
  platform.cpp
  process.cpp
  process_view.cpp
  signals.cpp
  zlib.cpp
  zlib_stream.cpp
  gzfile.cpp
  regex.cpp
  resolver.cpp
  mman.cpp
  pthread.cpp
  random.cpp
  scan.cpp
  search.cpp
  stdio.cpp
  stdio_memory.cpp
  stdio_print.cpp
  stdlib.cpp
  string.cpp
  system.cpp
  terminals.cpp
  syscalls.cpp
  threads.cpp
  time.cpp
  timers.cpp
  unwind.cpp
  users.cpp
  wide.cpp)
target_link_libraries(aa_bionic PUBLIC aa_elf aa_vfs aa_common)
target_link_libraries(aa_bionic PRIVATE aa_miniz aa_dns)
if(WIN32)
  target_link_libraries(aa_bionic PRIVATE bcrypt iphlpapi synchronization quadmath ws2_32)
endif()
