// Dependency of libaa_elftest*.so (DT_NEEDED): a function and data another library reaches
// through R_X86_64_GLOB_DAT, R_X86_64_JUMP_SLOT and R_X86_64_64.
int dep_data = 100;
int dep_value(void) { return 7; }
