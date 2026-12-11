// Empty stand-in for a system library (libc.so, liblog.so): linked against by native.c only
// to name it in DT_NEEDED (see samples/CMakeLists.txt).
int aa_empty_system_library;
