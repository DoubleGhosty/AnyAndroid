// References a strong symbol nobody defines: loading fails as bionic's dlopen does.
extern int nowhere(void);
int call_nowhere(void) { return nowhere(); }
