// The small headers of the C library that ports of Unix programs use (test_bionic.cpp,
// test_arm64.cpp), called as a library of the NDK calls them, on x86_64 and on arm64: search.h, the
// seeded random numbers, getopt.h, the environment, string.h's rarer functions, signal names and
// the older signal functions, what the machine and the process are. Expected results are bionic's
// (android-17.0.0_r1); the random numbers were computed apart from their recurrences. Each function
// returns 0, or the line of the first check that failed.
#include <stddef.h>
#include <stdint.h>

#define CHECK(c) do { if (!(c)) return __LINE__; } while (0)
enum { EPERM = 1, ENOENT = 2, ESRCH = 3, EINTR = 4, EAGAIN = 11, ENOMEM = 12, EINVAL = 22, ERANGE = 34 };

extern int* __errno(void);
#define errno (*__errno())
extern void *malloc(size_t), *realloc(void*, size_t), *memcpy(void*, const void*, size_t), *memset(void*, int, size_t);
extern void free(void*);
extern int memcmp(const void*, const void*, size_t), strcmp(const char*, const char*), snprintf(char*, size_t, const char*, ...);
extern size_t strlen(const char*);

static int same(const char* a, const char* b) { return a && !strcmp(a, b); }

// --- search.h ----------------------------------------------------------------------------------------

typedef struct { char* key; void* data; } ENTRY;
struct hsearch_data { void* table; unsigned unused[2]; };
extern int hcreate(size_t), hcreate_r(size_t, struct hsearch_data*), hsearch_r(ENTRY, int, ENTRY**, struct hsearch_data*);
extern void hdestroy(void), hdestroy_r(struct hsearch_data*);
extern ENTRY* hsearch(ENTRY, int);

int hash_tables(void) {
  static char names[200][8];
  ENTRY e, *found;
  CHECK(hcreate(4) != 0);
  for (long i = 0; i < 200; ++i) {  // grows several times
    snprintf(names[i], sizeof names[i], "k%ld", i);
    e.key = names[i];
    e.data = (void*)(i * 3);
    found = hsearch(e, 1);
    CHECK(found && found->key == names[i] && found->data == (void*)(i * 3));
  }
  char key[8];
  for (long i = 0; i < 200; ++i) {
    snprintf(key, sizeof key, "k%ld", i);
    e.key = key;
    e.data = 0;
    found = hsearch(e, 0);
    CHECK(found && found->key == names[i] && found->data == (void*)(i * 3));
  }
  e.key = "k7";  // already there: the entry kept
  e.data = (void*)1;
  CHECK(hsearch(e, 1)->data == (void*)21);
  e.key = "absent";
  CHECK(!hsearch(e, 0));
  struct hsearch_data other = {0};
  CHECK(hcreate_r(100, &other) && other.table);
  CHECK(hsearch_r(e, 0, &found, &other) == 0 && !found);
  CHECK(hsearch_r(e, 1, &found, &other) == 1 && found->key == e.key);
  CHECK(!hsearch(e, 0));
  hdestroy_r(&other);
  CHECK(!other.table);
  hdestroy();
  return 0;
}

extern void *tsearch(const void*, void**, int (*)(const void*, const void*)), *tfind(const void*, void* const*, int (*)(const void*, const void*));
extern void* tdelete(const void*, void**, int (*)(const void*, const void*));
extern void twalk(const void*, void (*)(const void*, int, int)), tdestroy(void*, void (*)(void*));

static int by_number(const void* a, const void* b) { return *(const int*)a - *(const int*)b; }
static char walked[256];
static size_t walked_length;
static void visit(const void* node, int order, int level) {
  walked_length += (size_t)snprintf(walked + walked_length, sizeof walked - walked_length, "%d%c%d ", **(int* const*)node,
                                    "<=>*"[order], level);
}
static int destroyed;
static void destroy(void* key) { destroyed += *(int*)key; }

int binary_trees(void) {
  static int keys[] = {50, 30, 70, 20, 40, 60, 80, 65};
  void* root = 0;
  for (int i = 0; i < 8; ++i) {
    void* node = tsearch(&keys[i], &root, by_number);
    CHECK(node && *(int**)node == &keys[i]);
  }
  int key = 40, none = 45;
  CHECK(*(int**)tfind(&key, &root, by_number) == &keys[4]);
  CHECK(*(int**)tsearch(&key, &root, by_number) == &keys[4]);
  CHECK(!tfind(&none, &root, by_number) && !tdelete(&none, &root, by_number));
  walked_length = 0;
  twalk(root, visit);
  CHECK(same(walked, "50<0 30<1 20*2 30=1 40*2 30>1 50=0 70<1 60<2 60=2 65*3 60>2 70=1 80*2 70>1 50>0 "));
  key = 80;
  CHECK(**(int**)tdelete(&key, &root, by_number) == 70);  // a leaf: its parent
  key = 50;
  CHECK(tdelete(&key, &root, by_number) != 0 && **(int**)root == 60);  // the root: its successor's place
  walked_length = 0;
  twalk(root, visit);
  CHECK(same(walked, "60<0 30<1 20*2 30=1 40*2 30>1 60=0 70<1 65*2 70=1 70>1 60>0 "));
  destroyed = 0;
  tdestroy(root, destroy);
  CHECK(destroyed == 60 + 30 + 20 + 40 + 70 + 65);
  CHECK(!tfind(&key, 0, by_number) && !tsearch(&key, 0, by_number));
  return 0;
}

extern void *lfind(const void*, const void*, size_t*, size_t, int (*)(const void*, const void*)), *lsearch(const void*, void*, size_t*, size_t, int (*)(const void*, const void*));
extern void insque(void*, void*), remque(void*);
extern void qsort_r(void*, size_t, size_t, int (*)(const void*, const void*, void*), void*);
struct link { struct link *next, *previous; int value; };
static int by_table(const void* a, const void* b, void* table) { return ((int*)table)[*(const int*)a] - ((int*)table)[*(const int*)b]; }

int arrays_and_lists(void) {
  int values[8] = {5, 3, 9}, key = 9, other = 4;
  size_t count = 3;
  CHECK(lfind(&key, values, &count, sizeof(int), by_number) == &values[2]);
  CHECK(!lfind(&other, values, &count, sizeof(int), by_number) && count == 3);
  CHECK(lsearch(&other, values, &count, sizeof(int), by_number) == &values[3] && count == 4 && values[3] == 4);
  CHECK(lsearch(&other, values, &count, sizeof(int), by_number) == &values[3] && count == 4);
  struct link a = {.value = 1}, b = {.value = 2}, c = {.value = 3};
  insque(&a, 0);
  insque(&c, &a);
  insque(&b, &a);
  CHECK(!a.previous && a.next == &b && b.previous == &a && b.next == &c && c.previous == &b && !c.next);
  remque(&b);
  CHECK(a.next == &c && c.previous == &a);
  int weights[] = {30, 10, 20, 0}, order[] = {0, 1, 2, 3};
  qsort_r(order, 4, sizeof(int), by_table, weights);
  CHECK(order[0] == 3 && order[1] == 1 && order[2] == 2 && order[3] == 0);
  return 0;
}

// --- random numbers ----------------------------------------------------------------------------------

extern long random(void), lrand48(void), mrand48(void), nrand48(unsigned short*), jrand48(unsigned short*);
extern void srandom(unsigned), srand(unsigned), srand48(long), lcong48(unsigned short*);
extern int rand(void), rand_r(unsigned*), getentropy(void*, size_t);
extern double drand48(void), erand48(unsigned short*);
extern unsigned short* seed48(unsigned short*);
extern char *initstate(unsigned, char*, size_t), *setstate(char*);
extern long getrandom(void*, size_t, unsigned);

int random_numbers(void) {
  CHECK(random() == 1804289383 && rand() == 846930886 && random() == 1681692777);  // unseeded: as with 1
  srandom(42);
  CHECK(random() == 71876166 && random() == 708592740 && random() == 1483128881);
  srand(0xfffffff0u);
  CHECK(rand() == 1596566566 && rand() == 1859841173);
  srandom(42);
  CHECK(random() == 71876166);
  static uint32_t small[8], middle[16], large[64], least[2];  // 32, 64, 256 and 8 bytes
  char* before = initstate(5, (char*)small, sizeof small);
  CHECK(before && before != (char*)small && random() == 526245433 && random() == 2030581801);
  CHECK(initstate(5, (char*)large, sizeof large) == (char*)small && random() == 1426026113);
  CHECK(initstate(5, (char*)middle, sizeof middle) == (char*)large && random() == 256049136);
  CHECK(initstate(1, (char*)least, sizeof least) == (char*)middle && random() == 1103527590);
  CHECK(!initstate(1, (char*)least, 7));
  CHECK(setstate((char*)small) == (char*)least && random() == 1856299167);  // each where it was
  CHECK(setstate((char*)large) == (char*)small && random() == 713739126 && random() == 1505728855);
  CHECK(setstate((char*)middle) == (char*)large && random() == 304529766);
  CHECK(setstate(before) == (char*)middle && random() == 708592740);
  unsigned seed = 1;
  CHECK(rand_r(&seed) == 1103527590 && seed == 1103527590u);

  CHECK(drand48() == 0.39646477376027534);  // unseeded
  srand48(7);
  CHECK(drand48() == 0.2664441967654092 && lrand48() == 1464659504 && mrand48() == 1140273416);
  unsigned short x[3] = {1, 2, 3};
  CHECK(nrand48(x) == 949179875 && x[0] == 59000 && x[1] == 43974 && x[2] == 28966);
  CHECK(jrand48(x) == 1130126687 && erand48(x) == 0.6541382528648185);
  unsigned short own[3] = {1, 2, 3}, *old = seed48(own);
  CHECK(old && old != own && lrand48() == 949179875);
  unsigned short all[7] = {1, 2, 3, 4, 5, 6, 7};
  lcong48(all);
  CHECK(lrand48() == 917510);

  unsigned char bytes[300] = {0}, zero[300] = {0};
  CHECK(getentropy(bytes, 256) == 0 && memcmp(bytes, zero, 256) && !memcmp(bytes + 256, zero, 44));
  CHECK(getentropy(bytes, 257) == -1 && errno == EINVAL);
  CHECK(getrandom(bytes, 300, 1) == 300 && memcmp(bytes + 256, zero, 44));
  CHECK(getrandom(bytes, 1, 8) == -1 && errno == EINVAL && getrandom(bytes, 1, 6) == -1);
  // As the process found them, for the other architecture's checks.
  unsigned short first[7] = {0x330e, 0xabcd, 0x1234, 0xe66d, 0xdeec, 5, 0xb};
  lcong48(first);
  srandom(1);
  return 0;
}

// --- getopt.h ----------------------------------------------------------------------------------------

struct option { const char* name; int has_arg; int* flag; int val; };
extern int opterr, optind, optopt, optreset;
extern char* optarg;
extern int getopt(int, char* const*, const char*), getopt_long(int, char* const*, const char*, const struct option*, int*);
extern int getopt_long_only(int, char* const*, const char*, const struct option*, int*), getsubopt(char**, char* const*, char**);

int program_options(void) {
  char* short_ones[] = {"p", "-ab", "-cvalue", "-c", "next", "rest", "-a", 0};
  CHECK(opterr == 1 && optind == 1 && optopt == '?' && !optarg);
  opterr = 0;
  CHECK(getopt(7, short_ones, "abc:") == 'a' && optind == 1);
  CHECK(getopt(7, short_ones, "abc:") == 'b' && optind == 2 && !optarg);
  CHECK(getopt(7, short_ones, "abc:") == 'c' && same(optarg, "value") && optind == 3);
  CHECK(getopt(7, short_ones, "abc:") == 'c' && same(optarg, "next") && optind == 5);
  CHECK(getopt(7, short_ones, "abc:") == -1 && optind == 5);  // stops at the first other argument
  char* bad[] = {"p", "-x", "-c", 0};
  optind = 1;
  optreset = 1;
  CHECK(getopt(3, bad, "ac:") == '?' && optopt == 'x');
  CHECK(getopt(3, bad, "ac:") == '?' && optopt == 'c');
  optind = 1;
  optreset = 1;
  CHECK(getopt(3, bad, ":ac:") == '?' && getopt(3, bad, ":ac:") == ':' && optopt == 'c');

  int verbose = 0, index = -1;
  const struct option longs[] = {
      {"verbose", 0, &verbose, 5}, {"file", 1, 0, 'f'}, {"level", 2, 0, 'l'}, {"filter", 1, 0, 'F'}, {0, 0, 0, 0}};
  char* mixed[] = {"p", "one", "--verbose", "--file=a", "two", "--file", "b", "--level", "--lev=3", "-s", "--", "three", 0};
  optind = 0;  // the GNU way to start again
  CHECK(getopt_long(12, mixed, "s", longs, &index) == 0 && verbose == 5 && index == 0);
  CHECK(getopt_long(12, mixed, "s", longs, &index) == 'f' && same(optarg, "a") && index == 1);
  CHECK(getopt_long(12, mixed, "s", longs, &index) == 'f' && same(optarg, "b"));
  CHECK(getopt_long(12, mixed, "s", longs, &index) == 'l' && !optarg);
  CHECK(getopt_long(12, mixed, "s", longs, &index) == 'l' && same(optarg, "3"));  // an abbreviation
  CHECK(getopt_long(12, mixed, "s", longs, &index) == 's');
  CHECK(getopt_long(12, mixed, "s", longs, &index) == -1 && optind == 9);
  CHECK(same(mixed[9], "one") && same(mixed[10], "two") && same(mixed[11], "three"));  // moved after the options
  char* wrong[] = {"p", "--fil", "--verbose=1", "--none", "--file", 0};
  optind = 0;
  CHECK(getopt_long(5, wrong, "", longs, 0) == '?' && optopt == 0);  // ambiguous
  CHECK(getopt_long(5, wrong, "", longs, 0) == '?' && optopt == 0);
  CHECK(getopt_long(5, wrong, "", longs, 0) == '?' && optopt == 0);
  CHECK(getopt_long(5, wrong, "", longs, 0) == '?' && optopt == 'f');
  char* single[] = {"p", "-file", "x", "-s", 0};
  optind = 0;
  CHECK(getopt_long_only(4, single, "s", longs, 0) == 'f' && same(optarg, "x"));
  CHECK(getopt_long_only(4, single, "s", longs, 0) == 's' && getopt_long_only(4, single, "s", longs, 0) == -1);
  char* in_order[] = {"p", "word", "-s", 0};
  optind = 0;
  CHECK(getopt_long(3, in_order, "-s", longs, 0) == 1 && same(optarg, "word"));
  CHECK(getopt_long(3, in_order, "-s", longs, 0) == 's');
  CHECK(getopt_long(3, in_order, "-s", longs, 0) == -1);  // the end: no pointer into these arguments is kept
  opterr = optind = 1;  // as the process found them, for the other architecture's checks
  optopt = '?';
  optarg = 0;

  char text[] = " ro,size=10, other rw", *at = text, *value;
  char* const tokens[] = {"rw", "ro", "size", 0};
  CHECK(getsubopt(&at, tokens, &value) == 1 && !value);
  CHECK(getsubopt(&at, tokens, &value) == 2 && same(value, "10"));
  CHECK(getsubopt(&at, tokens, &value) == -1 && *at == 'r');
  CHECK(getsubopt(&at, tokens, &value) == 0 && getsubopt(&at, tokens, &value) == -1 && !*at);
  return 0;
}

// --- the environment ---------------------------------------------------------------------------------

extern char** environ;
extern char* getenv(const char*);
extern int setenv(const char*, const char*, int), unsetenv(const char*), putenv(char*), clearenv(void);

int environment_table(void) {
  static char own[] = "AA_OWN=first";
  CHECK(putenv(own) == 0 && getenv("AA_OWN") == own + 7);  // the caller's string itself
  memcpy(own + 7, "other", 5);
  CHECK(same(getenv("AA_OWN"), "other"));
  CHECK(setenv("AA_OWN", "no", 0) == 0 && same(getenv("AA_OWN"), "other"));
  CHECK(setenv("AA_OWN", "yes", 1) == 0 && same(getenv("AA_OWN"), "yes") && same(own, "AA_OWN=other"));
  CHECK(putenv("AA_NONE") == -1 && errno == EINVAL && setenv("A=B", "", 1) == -1 && setenv("", "", 1) == -1);
  errno = 0;
  CHECK(!getenv("AA_OWN=yes") && errno == EINVAL && !getenv(""));
  CHECK(unsetenv("AA_OWN") == 0 && !getenv("AA_OWN"));
  char** before = environ;
  char* mine[] = {"AA_X=1", "AA_Y=2", "AA_X=3", 0};
  environ = mine;  // a program may give another table
  CHECK(same(getenv("AA_X"), "1") && same(getenv("AA_Y"), "2"));
  CHECK(setenv("AA_Z", "4", 1) == 0 && environ != mine && same(environ[3], "AA_Z=4") && !mine[3]);
  CHECK(unsetenv("AA_X") == 0 && !getenv("AA_X") && same(environ[0], "AA_Y=2"));
  CHECK(clearenv() == 0 && !environ && !getenv("AA_Y"));
  CHECK(setenv("AA_W", "5", 1) == 0 && same(environ[0], "AA_W=5") && !environ[1]);
  environ = before;
  return 0;
}

// --- strings -----------------------------------------------------------------------------------------

extern char *stpncpy(char*, const char*, size_t), *strchrnul(const char*, int), *dirname(const char*);
extern void *memccpy(void*, const void*, int, size_t), *memset_explicit(void*, int, size_t), *reallocarray(void*, size_t, size_t);
extern void swab(const void*, void*, long), free_sized(void*, size_t);
extern int ffs(int), ffsl(long), ffsll(long long), toascii(int), _toupper(int), _tolower(int);
extern const char *__gnu_basename(const char*), *strerrorname_np(int);

int rarer_strings(void) {
  char buffer[8] = "#######";
  CHECK(stpncpy(buffer, "abc", 6) == buffer + 3 && !memcmp(buffer, "abc\0\0\0#", 8));
  CHECK(stpncpy(buffer, "vwxyz", 3) == buffer + 3 && !memcmp(buffer, "vwx\0", 4));
  const char* text = "key=value";
  CHECK(strchrnul(text, '=') == text + 3 && strchrnul(text, '!') == text + 9 && strchrnul(text, 0) == text + 9);
  memset_explicit(buffer, '#', 8);
  CHECK(memccpy(buffer, text, '=', 8) == buffer + 4 && !memcmp(buffer, "key=####", 8));
  CHECK(!memccpy(buffer, text, '!', 6) && !memcmp(buffer, "key=va##", 8));
  swab("123456", buffer, 5);
  CHECK(!memcmp(buffer, "2143va##", 8));
  CHECK(ffs(0) == 0 && ffs(0x50) == 5 && ffs((int)0x80000000) == 32 && ffsl(1L << 40) == 41 && ffsll(0) == 0);
  CHECK(toascii(0xe1) == 0x61 && _toupper('q') == 'Q' && _tolower('Q') == 'q');
  CHECK(same(dirname("/usr/lib/"), "/usr") && same(dirname("/usr"), "/") && same(dirname("usr"), "."));
  CHECK(same(dirname("/"), "/") && same(dirname("///"), "/") && same(dirname("a//b//"), "a") && same(dirname(""), ".") && same(dirname(0), "."));
  CHECK(same(__gnu_basename("/usr/lib/"), "") && same(__gnu_basename("/usr/lib"), "lib") && same(__gnu_basename("lib"), "lib"));
  CHECK(same(strerrorname_np(EINVAL), "EINVAL") && !strerrorname_np(-1) && !strerrorname_np(4000));
  char* p = reallocarray(0, 10, 4);
  CHECK(p && (p[39] = 1));
  errno = 0;
  CHECK(!reallocarray(p, SIZE_MAX / 2, 4) && errno == ENOMEM);
  free_sized(p, 40);
  return 0;
}

// --- signals -----------------------------------------------------------------------------------------

extern const char* const sys_siglist[65];
extern const char* const sys_signame[65];
extern char* strsignal(int);
extern int sig2str(int, char*), str2sig(const char*, int*), __libc_current_sigrtmin(void), __libc_current_sigrtmax(void);
typedef void (*handler)(int);
struct sigaction { int sa_flags; int pad; handler sa_handler; unsigned long sa_mask; void (*sa_restorer)(void); };
struct stack { void* sp; int flags; size_t size; };
extern int sigaction(int, const void*, void*), raise(int), sighold(int), sigrelse(int), sigignore(int), sigpause(int), pause(void);
extern int siginterrupt(int, int), sigblock(int), sigsetmask(int), killpg(int, int), sigaltstack(const struct stack*, struct stack*);
extern int sigprocmask(int, const unsigned long*, unsigned long*), sigsuspend(const unsigned long*), pthread_kill(long, int), usleep(unsigned);
extern int sigtimedwait(const unsigned long*, void*, const long*), getpgrp(void);
extern handler signal(int, handler), sigset(int, handler);
extern int pthread_create(long*, const void*, void* (*)(void*), void*), pthread_join(long, void**);
extern long pthread_self(void);
enum { USR1 = 10, USR2 = 12 };
#define BIT(sig) (1ul << ((sig) - 1))

int signal_names(void) {
  CHECK(same(strsignal(11), "Segmentation fault") && same(sys_siglist[1], "Hangup") && same(sys_signame[31], "SYS"));
  CHECK(!sys_siglist[0] && !sys_siglist[32] && !sys_signame[64]);
  CHECK(same(strsignal(0), "Unknown signal 0") && same(strsignal(31), "Unknown signal 31") && same(strsignal(33), "Unknown signal 33"));
  CHECK(__libc_current_sigrtmin() == 42 && __libc_current_sigrtmax() == 64);
  CHECK(same(strsignal(42), "Real-time signal 0") && same(strsignal(64), "Real-time signal 22"));
  char text[32];
  int sig = 0;
  CHECK(sig2str(9, text) == 0 && same(text, "KILL") && sig2str(42, text) == 0 && same(text, "RTMIN"));
  CHECK(sig2str(44, text) == 0 && same(text, "RTMIN+2") && sig2str(63, text) == 0 && same(text, "RTMAX-1"));
  CHECK(sig2str(0, text) == -1 && sig2str(35, text) == -1 && sig2str(65, text) == -1);
  CHECK(str2sig("TERM", &sig) == 0 && sig == 15 && str2sig("RTMAX", &sig) == 0 && sig == 64);
  CHECK(str2sig("RTMIN+3", &sig) == 0 && sig == 45 && str2sig("RTMAX-2", &sig) == 0 && sig == 62 && str2sig("9", &sig) == 0 && sig == 9);
  CHECK(str2sig("SIGTERM", &sig) == -1 && str2sig("RTMIN+99", &sig) == -1 && str2sig("35", &sig) == -1 && str2sig("99", &sig) == -1);
  return 0;
}

static volatile int caught;
static void count(int sig) { caught += sig; }
static void* tell(void* arg) {  // signals the thread after a while
  long* to = arg;
  usleep(60000);
  return (void*)(long)pthread_kill(to[0], (int)to[1]);
}

int older_signals(void) {
  caught = 0;
  CHECK(sigset(USR1, count) == 0);
  CHECK(sighold(USR1) == 0 && raise(USR1) == 0 && caught == 0);
  CHECK(sigrelse(USR1) == 0 && caught == USR1);
  CHECK(sigset(USR1, (handler)2) == count);     // SIG_HOLD: blocked, the action kept
  CHECK(sigset(USR1, count) == (handler)2);     // unblocked
  CHECK(sigblock(1 << (USR2 - 1)) == 0 && sigsetmask(0) == 1 << (USR2 - 1));
  CHECK(sigignore(USR2) == 0 && raise(USR2) == 0 && signal(USR2, count) == (handler)1);
  struct sigaction act;
  CHECK(siginterrupt(USR2, 1) == 0 && sigaction(USR2, 0, &act) == 0 && !(act.sa_flags & 0x10000000));
  CHECK(siginterrupt(USR2, 0) == 0 && sigaction(USR2, 0, &act) == 0 && (act.sa_flags & 0x10000000) && act.sa_handler == count);
  CHECK(sighold(0) == -1 && errno == EINVAL && killpg(-1, 0) == -1 && errno == EINVAL && killpg(getpgrp(), 0) == 0);
  caught = 0;
  CHECK(killpg(getpgrp(), USR2) == 0 && caught == USR2);

  // Waits that a signal of another thread ends, each three times: pending or not when they start.
  for (int i = 0; i < 3; ++i) {
    long thread, to[2] = {pthread_self(), USR1};
    void* sent;
    caught = 0;
    CHECK(pthread_create(&thread, 0, tell, to) == 0);
    errno = 0;
    CHECK(pause() == -1 && errno == EINTR && caught == USR1);
    CHECK(pthread_join(thread, &sent) == 0 && !sent);
    unsigned long all_but = ~BIT(USR2), before;
    CHECK(sighold(USR2) == 0);
    to[1] = USR2;
    CHECK(pthread_create(&thread, 0, tell, to) == 0);
    CHECK(sigsuspend(&all_but) == -1 && errno == EINTR && caught == USR1 + USR2);
    CHECK(sigprocmask(0, 0, &before) == 0 && before == BIT(USR2));  // the mask put back
    CHECK(pthread_join(thread, &sent) == 0 && !sent);
    CHECK(raise(USR2) == 0 && caught == USR1 + USR2 && sigpause(USR2) == -1 && caught == USR1 + 2 * USR2);
    // sigtimedwait: another signal's handler ends it, its own signal is taken, its time runs out.
    to[1] = USR1;
    unsigned long wanted = BIT(USR2);
    long limit[2] = {5, 0}, brief[2] = {0, 20000000};
    CHECK(pthread_create(&thread, 0, tell, to) == 0);
    CHECK(sigtimedwait(&wanted, 0, limit) == -1 && errno == EINTR && caught == 2 * USR1 + 2 * USR2);
    CHECK(pthread_join(thread, &sent) == 0 && !sent);
    to[1] = USR2;
    CHECK(pthread_create(&thread, 0, tell, to) == 0);
    CHECK(sigtimedwait(&wanted, 0, limit) == USR2 && caught == 2 * USR1 + 2 * USR2);
    CHECK(pthread_join(thread, &sent) == 0 && !sent);
    CHECK(sigtimedwait(&wanted, 0, brief) == -1 && errno == EAGAIN);
    brief[1] = 1000000000;
    CHECK(sigtimedwait(&wanted, 0, brief) == -1 && errno == EINVAL);
    CHECK(sigrelse(USR2) == 0);
  }

  static char memory[16384];
  struct stack mine = {memory, 0, sizeof memory}, old, off = {0, 2, 0};
  CHECK(sigaltstack(0, &old) == 0 && old.flags == 2);
  CHECK(sigaltstack(&mine, &old) == 0 && sigaltstack(0, &old) == 0 && old.sp == memory && old.size == sizeof memory && !old.flags);
  mine.size = 100;
  CHECK(sigaltstack(&mine, 0) == -1 && errno == ENOMEM);
  mine.flags = 8;
  CHECK(sigaltstack(&mine, 0) == -1 && errno == EINVAL && sigaltstack(&off, &old) == 0 && old.sp == memory);
  signal(USR1, 0);
  signal(USR2, 0);
  return 0;
}

// --- the machine and the process ---------------------------------------------------------------------

struct sysinfo { long uptime; unsigned long loads[3], totalram, freeram, sharedram, bufferram, totalswap, freeswap; unsigned short procs, pad; unsigned long totalhigh, freehigh; unsigned mem_unit; };
struct mallinfo { size_t arena, ordblks, smblks, hblks, hblkhd, usmblks, fsmblks, uordblks, fordblks, keepcost; };
extern int sysinfo(struct sysinfo*), getloadavg(double*, int), get_nprocs(void), get_nprocs_conf(void), getrusage(int, long*);
extern long get_phys_pages(void), get_avphys_pages(void), sysconf(int), times(long*);
extern unsigned long getauxval(unsigned long);
extern int getpid(void), getppid(void), getpgid(int), getsid(int), setpgid(int, int), setpgrp(void);
extern unsigned getuid(void), getgid(void);
extern int getresuid(unsigned*, unsigned*, unsigned*), getresgid(unsigned*, unsigned*, unsigned*), setuid(unsigned), seteuid(unsigned), setresgid(unsigned, unsigned, unsigned), setreuid(unsigned, unsigned);
extern int getgroups(int, unsigned*), getgrouplist(const char*, unsigned, unsigned*, int*), initgroups(const char*, unsigned), personality(unsigned long), nice(int), getpriority(int, unsigned);
extern int mallopt(int, int);
extern struct mallinfo mallinfo(void);

int machine_and_process(void) {
  struct sysinfo info = {0};
  CHECK(sizeof info == 112 && sysinfo(&info) == 0 && info.uptime > 0 && info.mem_unit == 1 && info.procs > 0);
  CHECK(info.totalram > info.freeram && info.freeram > 0 && info.freeswap <= info.totalswap);
  CHECK(get_phys_pages() == (long)(info.totalram / 4096) && get_phys_pages() == sysconf(0x62) && get_avphys_pages() > 0);
  CHECK(get_nprocs() >= 1 && get_nprocs() <= get_nprocs_conf() && get_nprocs() == sysconf(0x61));
  double load[4] = {-1, -1, -1, -1};
  CHECK(getloadavg(load, 4) == 3 && load[0] >= 0 && load[2] >= 0 && load[3] == -1 && getloadavg(load, -1) == -1);
  CHECK(getauxval(6) == 4096 && getauxval(16) != 0);
  errno = 0;
  CHECK(getauxval(999) == 0 && errno == ENOENT);

  volatile unsigned long work = 0;
  long usage[18], cpu[4];
  long start = times(cpu);
  do {  // until some processor time shows
    for (int i = 0; i < 5000000; ++i) work += (unsigned long)i;
    CHECK(getrusage(0, usage) == 0);
  } while (usage[0] * 1000000 + usage[1] < 50000);
  CHECK(usage[1] < 1000000 && usage[3] < 1000000 && usage[4] > 1000 && usage[8] > 0);  // times, ru_maxrss, ru_minflt
  CHECK(times(cpu) >= start && cpu[0] >= 5 && cpu[2] == 0);
  CHECK(getrusage(1, usage) == 0 && getrusage(-1, usage) == 0 && usage[0] == 0 && getrusage(7, usage) == -1 && errno == EINVAL);

  CHECK(getppid() > 0 && getppid() != getpid() && getpgrp() == getpgid(0) && getpgid(getpid()) == getpgrp() && getsid(0) > 0);
  CHECK(getpgid(-1) == -1 && errno == EINVAL && getpgid(getpid() + 1) == -1 && errno == ESRCH);
  CHECK(setpgrp() == 0 && setpgid(0, getpid()) == 0 && setpgid(0, getpid() + 4) == -1 && errno == EPERM);
  unsigned r, e, s;
  CHECK(getresuid(&r, &e, &s) == 0 && r == getuid() && e == r && s == r);
  CHECK(getresgid(&r, &e, &s) == 0 && r == getgid() && e == r && s == r);
  CHECK(setuid(getuid()) == 0 && seteuid(getuid()) == 0 && setreuid(-1u, getuid()) == 0 && setresgid(-1u, -1u, -1u) == 0);
  CHECK(setuid(0) == -1 && errno == EPERM && initgroups("root", 0) == -1);
  unsigned groups[16];
  int count = getgroups(0, 0);
  CHECK(count >= 2 && getgroups(16, groups) == count && groups[0] == 3003 && getgroups(1, groups) == -1 && errno == EINVAL);
  int room = 0;
  CHECK(getgrouplist("u", 5, groups, &room) == -1 && room == 1 && getgrouplist("u", 5, groups, &room) == 1 && groups[0] == 5);
  CHECK(personality(0xffffffff) == 0);
  CHECK(nice(5) == getpriority(0, 0) && nice(100) == 19 && nice(-100) == -20 && nice(20) == 0);

  struct mallinfo before = mallinfo();
  CHECK(before.arena > 0 && before.uordblks > 0);
  char* big = malloc(8 << 20);
  struct mallinfo during = mallinfo();
  free(big);
  CHECK(during.uordblks >= before.uordblks + (8 << 20));
  CHECK(mallopt(-101, 0) == 1 && mallopt(-100, 1) == 1 && mallopt(12345, 0) == 0 && mallopt(-204, 0) == 1);
  CHECK(mallopt(-203, 1) == 1);  // M_BIONIC_ZERO_INIT
  for (int i = 0; i < 50; ++i) {
    unsigned char* p = malloc(1000);
    CHECK(p);
    for (int j = 0; j < 1000; ++j) CHECK(p[j] == 0);
    memset(p, 0xa5, 1000);
    free(p);
  }
  CHECK(mallopt(-203, 0) == 1);
  return 0;
}
