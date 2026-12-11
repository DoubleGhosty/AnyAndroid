// ELF TLS (PT_TLS, -fno-emulated-tls as from API 29), not supported yet.
__thread int per_thread = 3;
int get_per_thread(void) { return per_thread; }
