// A TLS variable defined here and used by libaa_elftls_user.so (tls_user.c).
__thread int shared_counter = 5;
int dep_counter(void) { return shared_counter; }
