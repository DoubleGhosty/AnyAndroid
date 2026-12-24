// Library of the bionic tests (test_bionic.cpp, bionic_regular_expressions): regex.h as an NDK
// library uses it, then umask and exec. The structures are regex.h's (LP64). Each function returns
// 0, or the number of the first check that failed.
#include <stddef.h>
#include <stdint.h>

typedef struct { int re_magic; size_t re_nsub; const char* re_endp; void* re_g; } regex_t;
typedef struct { int64_t rm_so, rm_eo; } regmatch_t;
enum { REG_EXTENDED = 1, REG_ICASE = 2, REG_NOSUB = 4, REG_NEWLINE = 8, REG_NOSPEC = 16, REG_PEND = 32, REG_GNU = 0400 };
enum { REG_NOTBOL = 1, REG_NOTEOL = 2, REG_STARTEND = 4, REG_ATOI = 255, REG_ITOA = 0400 };
enum { NONE = 1, BADPAT, ECOLLATE, ECTYPE, EESCAPE, ESUBREG, EBRACK, EPAREN, EBRACE, BADBR, ERANGE, ESPACE, BADRPT, EMPTY, ASSERT, INVARG };

extern int regcomp(regex_t*, const char*, int);
extern int regexec(const regex_t*, const char*, size_t, regmatch_t*, int);
extern size_t regerror(int, const regex_t*, char*, size_t);
extern void regfree(regex_t*);
extern int snprintf(char*, size_t, const char*, ...);
extern int strcmp(const char*, const char*);
extern unsigned umask(unsigned);
extern int execvp(const char*, char* const*);
extern int execv(const char*, char* const*);
extern int* __errno(void);

#define E REG_EXTENDED
// The bounds of the match and of each group ("-" when unset), "no", or the error of regcomp.
static const struct { int flags; const char *pattern, *subject; int eflags; const char* expected; } kCases[] = {
    {E, "a|ab|abc", "xabcd", 0, "1,4"},                      // the longest, not the first branch
    {E, "(a|ab)(c|bcd)(d*)", "abcd", 0, "0,4 0,2 2,3 3,4"},  // each group the longest it can
    {E, "(a*)(ab)*(b*)", "abb", 0, "0,3 0,1 - 1,3"},
    {E, "(a|b)*c", "abac", 0, "0,4 2,3"},                    // the last turn
    {E, "(x)?(y)", "y", 0, "0,1 - 0,1"},
    {E, "()", "a", 0, "0,0 0,0"},
    {E, "a{2}b{0,1}c{1,}", "aaacc", 0, "1,5"},
    {E, "(ab){2,3}", "ababababab", 0, "0,6 4,6"},
    {E, "a{0}b", "ab", 0, "1,2"},
    {E, "a)", "a)", 0, "0,2"},                               // an ordinary ')'
    {E, "a{,3}", "aaaa", 0, "10"},
    {E, "a{x", "a{x", 0, "13"},
    {E, "^[[:alpha:]_][[:alnum:]_]*$", "_id9", 0, "0,4"},
    {E, "[^[:space:]]+", "  mot suite", 0, "2,5"},
    {E, "[]a-c-]+", "x-]b", 0, "1,4"},
    {E, "[[.hyphen.][=a=]]+", "b-a-", 0, "1,4"},
    {E, "[[:<:]]the[[:>:]]", "other the", 0, "6,9"},
    {E, "\\<mot\\>", "xmot mot", 0, "5,8"},
    {E, "a.c", "a\nc", 0, "0,3"},
    {E | REG_NEWLINE, "a.c", "a\nc", 0, "no"},
    {E | REG_NEWLINE, "a[^b]c", "a\nc", 0, "no"},
    {E | REG_NEWLINE, "^b$", "a\nb\nc", 0, "2,3"},
    {E, "^b$", "a\nb\nc", 0, "no"},
    {E | REG_ICASE, "straße[a-c]", "STRAßEB", 0, "0,8"},     // bytes: ASCII letters only
    {E, "^.{3}$", "é!", 0, "0,3"},                           // a byte at a time
    {E, "^a", "a", REG_NOTBOL, "no"},
    {E, "a$", "a", REG_NOTEOL, "no"},
    {E, "()|b", "b", REG_NOTBOL, "0,1 -"},
    {E | REG_NOSUB, "(a)b", "ab", 0, "0,0"},                 // the matches left as they were
    {0, "a\\{2\\}\\(b*\\)c", "aabbc", 0, "0,5 2,4"},
    {0, "a+b?(c|d)", "a+b?(c|d)", 0, "0,9"},                 // ordinary in the basic syntax
    {0, "*a", "*a", 0, "0,2"},
    {0, "\\(^a\\)$", "a", 0, "0,1 0,1"},
    {0, "a^b$c", "a^b$c", 0, "0,5"},
    {0, "\\(.*\\)-\\1$", "x-ab-ab", 0, "2,7 2,4"},
    {0, "\\([ab]*\\)\\1", "abaab", 0, "0,0 0,0"},
    {0, "\\(a*\\)\\1b", "aaaab", 0, "0,5 0,2"},
    {REG_NOSPEC, "a.*(", "xa.*(", 0, "1,5"},
    {REG_GNU | E, "\\bmot\\b|\\w+\\s\\S", "un mot", 0, "0,4"},
    {REG_GNU | E, "(a)\\1|\\`z\\'", "baa", 0, "1,3 1,2"},
    {REG_GNU, "a\\|b\\+c\\?", "xbbc", 0, "1,4"},
    {E, "", "", 0, "14"}, {E, "a|", "", 0, "14"}, {E, "(|a)", "", 0, "14"}, {E, "a||b", "", 0, "14"},
    {E, "*a", "", 0, "13"}, {E, "a**", "", 0, "13"}, {E, "^*", "", 0, "13"}, {0, "\\{1\\}", "", 0, "13"},
    {E, "(a", "", 0, "8"}, {0, "a\\)", "", 0, "8"}, {E, "[a", "", 0, "7"}, {E, "a{1", "", 0, "9"},
    {E, "a{2,1}", "", 0, "10"}, {E, "a{256}", "", 0, "10"}, {E, "a{1x}", "", 0, "10"}, {E, "[b-a]", "", 0, "11"},
    {E, "[a--b]", "", 0, "11"}, {E, "[[:mot:]]", "", 0, "4"}, {E, "[[.mot.]]", "", 0, "3"}, {E, "a\\", "", 0, "5"},
    {E, "\\d", "", 0, "5"}, {0, "\\1\\(a\\)", "", 0, "6"}, {E | REG_NOSPEC, "a", "", 0, "16"},
};

static void show(const regex_t* re, const regmatch_t* m, char* out, size_t size) {
  size_t n = 0;
  for (size_t i = 0; i <= re->re_nsub; ++i) {
    if (m[i].rm_so < 0) n += (size_t)snprintf(out + n, size - n, i ? " -" : "-");
    else n += (size_t)snprintf(out + n, size - n, "%s%d,%d", i ? " " : "", (int)m[i].rm_so, (int)m[i].rm_eo);
  }
}

// 1 to N: the case; 1000 and over: the other checks.
int regular_expressions(void) {
  char out[200];
  for (size_t i = 0; i < sizeof kCases / sizeof kCases[0]; ++i) {
    regex_t re;
    regmatch_t m[6] = {{0, 0}};
    int e = regcomp(&re, kCases[i].pattern, kCases[i].flags);
    if (e) {
      snprintf(out, sizeof out, "%d", e);
    } else {
      e = regexec(&re, kCases[i].subject, 6, m, kCases[i].eflags);
      if (e == NONE) snprintf(out, sizeof out, "no");
      else if (e) return 500 + (int)i;
      else if (kCases[i].flags & REG_NOSUB) snprintf(out, sizeof out, "%d,%d", (int)m[0].rm_so, (int)m[0].rm_eo);
      else show(&re, m, out, sizeof out);
      if (!e && !(kCases[i].flags & REG_NOSUB) && re.re_nsub < 5 && m[5].rm_so != -1) return 600 + (int)i;
      regfree(&re);
    }
    if (strcmp(out, kCases[i].expected) != 0) return (int)i + 1;
  }

  // A part of the subject, offsets from its start; a pattern with a length.
  regex_t re;
  regmatch_t m[2] = {{3, 6}, {0, 0}};
  if (regcomp(&re, "^(b+)", REG_EXTENDED) != 0) return 1000;
  if (regexec(&re, "aaabbbbb", 2, m, REG_STARTEND) != 0) return 1001;
  if (m[0].rm_so != 3 || m[0].rm_eo != 6 || m[1].rm_so != 3 || m[1].rm_eo != 6) return 1002;
  regfree(&re);
  if (regexec(&re, "b", 0, NULL, 0) != BADPAT) return 1003;  // freed
  static const char kPattern[] = "a\0b*c";
  re.re_endp = kPattern + 4;
  if (regcomp(&re, kPattern, REG_PEND) != 0) return 1004;
  m[0].rm_so = 0, m[0].rm_eo = 4;
  if (regexec(&re, "a\0bb", 1, m, REG_STARTEND) != 0 || m[0].rm_eo != 4) return 1005;
  regfree(&re);

  // A pattern that a matcher trying every way would take for ever on.
  if (regcomp(&re, "(a*)*(a|aa)*(a*a*)*b", REG_EXTENDED) != 0) return 1010;
  if (regexec(&re, "aaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaaa", 2, m, 0) != NONE) return 1011;
  regfree(&re);

  if (regerror(EPAREN, NULL, out, sizeof out) != 25 || strcmp(out, "parentheses not balanced") != 0) return 1020;
  if (regerror(EPAREN, NULL, out, 5) != 25 || strcmp(out, "pare") != 0) return 1021;
  if (regerror(EPAREN, NULL, NULL, 0) != 25) return 1022;
  if (regerror(99, NULL, out, sizeof out) != 34 || strcmp(out, "*** unknown regexp error code ***") != 0) return 1023;
  if (regerror(REG_ITOA | EBRACK, NULL, out, sizeof out) != 11 || strcmp(out, "REG_EBRACK") != 0) return 1024;
  re.re_endp = "REG_BADRPT";
  if (regerror(REG_ATOI, &re, out, sizeof out) != 3 || strcmp(out, "13") != 0) return 1025;
  return 0;
}

// The mask an application starts with, and exec: no other program runs in this process.
int umask_and_exec(const char* present) {
  if (umask(022) != 077) return 1;
  volatile unsigned more = 01077;
  if (umask(more) != 022 || umask(077) != 077) return 2;  // the permission bits only
  char* argv[] = {(char*)"x", NULL};
  *__errno() = 0;
  if (execvp("aa_no_such_program", argv) != -1 || *__errno() != 2) return 3;  // ENOENT
  if (execvp("", argv) != -1 || *__errno() != 2) return 4;
  if (execv(present, argv) != -1 || *__errno() != 38) return 5;  // ENOSYS
  if (execvp("/data", argv) != -1 || *__errno() != 13) return 6;  // EACCES: a directory
  return 0;
}
