// Faults outside the library that causes them (tests of `native load --call`): in a function of the host given a bad
// pointer, and at an address where there is no code. The process ends, and says where.
typedef __SIZE_TYPE__ size_t;
size_t strlen(const char* s);

static const char* volatile bad = (const char*)0x10;
static int (*volatile nowhere)(void) = (int (*)(void))0x20;

__attribute__((visibility("default"))) int host_fault(void) { return (int)strlen(bad) + 1; }
__attribute__((visibility("default"))) int call_nowhere(void) { return nowhere() + 1; }
