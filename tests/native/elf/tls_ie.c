// The initial-exec TLS model in a shared object (R_X86_64_TPOFF64): refused for a dlopened
// library, as bionic refuses it.
__attribute__((tls_model("initial-exec"))) __thread int ie = 1;
int get_ie(void) { return ie; }
