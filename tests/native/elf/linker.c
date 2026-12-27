// Libraries linked together (tests/unit/linked_group.h), one source built several times. ROOT needs LEFT and RIGHT,
// which need each other; ALONE uses ROOT's symbol without naming it. PROVIDER has two versions of one function, and
// the USERs were linked against older or newer forms of it. CFI and COUNTER are ndk_dl.c's. Expected results are bionic's (linker.cpp, linker_soinfo.cpp).
extern int same(void);
extern int root_value(void);
extern void note(char who);
extern int answer(void);

#if defined(ROOT)
volatile char trace[8];  // volatile: clang would run the constructor itself
static volatile int count;
extern volatile char whole_trace[] __attribute__((weak));  // the test's, which outlives this library
void note(char who) {
  if (whole_trace) whole_trace[count] = who;
  trace[count++] = who;
}
int root_value(void) { return 40; }
__attribute__((constructor)) static void begin(void) { note('O'); }
__attribute__((destructor)) static void end(void) { note('o'); }
#elif defined(LEFT)
int same(void) { return 1; }
int left_value(void) { return root_value() + same(); }  // its user's function
__attribute__((constructor)) static void begin(void) { note('L'); }
__attribute__((destructor)) static void end(void) { note('l'); }
#elif defined(RIGHT)
extern int left_value(void);
int same(void) { return 2; }
int right_calls_same(void) { return same(); }  // LEFT's, first in the breadth-first order
int (*const right_same)(void) = same;
int right_value(void) { return left_value() + 1; }
__attribute__((constructor)) static void begin(void) { note('R'); }
__attribute__((destructor)) static void end(void) { note('r'); }
#elif defined(ALONE)
int alone_value(void) { return root_value(); }
#elif defined(PROVIDER_OLD)
int answer(void) { return 1; }
#elif defined(PROVIDER)
int answer_one(void) { return 1; }
int answer_two(void) { return 2; }
__asm__(".symver answer_one, answer@ONE");
__asm__(".symver answer_two, answer@@TWO");
int only_two(void) { return 22; }
#elif defined(USER)
int user_answer(void) { return answer(); }
#elif defined(CFI)  // built with -fsanitize=cfi-icall between libraries
typedef int (*function)(void);
static int other_type(double d) { return (int)d + 1; }
int (*const wrong)(double) = other_type;
int right(void) { return 6; }
int call_it(function f) { return f(); }
int call_wrong(void) { return call_it((function)wrong); }
#elif defined(COUNTER)
static int value;
int add_one(void) { return ++value; }
#endif
