// References strong symbols nobody defines: loading fails as bionic's dlopen does, on the first one,
// before any code of the library runs.
extern int nowhere(void);
extern int elsewhere(void);
int call_nowhere(void) { return nowhere(); }
int call_elsewhere(void) { return elsewhere(); }
__attribute__((constructor)) static void never(void) { __builtin_trap(); }
