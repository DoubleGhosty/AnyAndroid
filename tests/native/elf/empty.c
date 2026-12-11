// Empty stand-in for a system library (libc.so, libm.so, libdl.so, liblog.so): linked against
// by bionic.c only to name it in DT_NEEDED (see CMakeLists.txt).
int aa_empty_system_library;
