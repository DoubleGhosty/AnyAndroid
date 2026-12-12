// A TLS variable of another library (libaa_elftls_dep.so): R_X86_64_DTPMOD64 and DTPOFF64
// against an undefined symbol, resolved in the dependency's module.
extern __thread int shared_counter;
int user_bump(void) { return ++shared_counter; }
