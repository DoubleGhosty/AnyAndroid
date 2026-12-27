// A dynamic executable of the device (a PIE with PT_INTERP, as the NDK links one), started by an
// application with ProcessBuilder (ExecProbe, e2e-host-exec*): anyandroid elf-exec runs it as
// bionic's linker would, through its entry point and __libc_init. It answers each line of its
// standard input as an interactive engine does (a GTP engine such as GnuGo's), flushing every
// answer, and ends with an exit status of its own. Built for x86_64 and AArch64 without the NDK:
// _start and _start_main below are those of bionic's crtbegin.c (android-17.0.0_r1).
// Declarations are bionic's, LP64.
#include <stddef.h>
#include <stdint.h>

typedef struct __sFILE FILE;
extern FILE* stdin;
extern FILE* stdout;
extern FILE* stderr;
extern char* fgets(char*, int, FILE*);
extern int printf(const char*, ...);
extern int fprintf(FILE*, const char*, ...);
extern int fflush(FILE*);
extern char* getenv(const char*);
extern int toupper(int);
extern size_t strlen(const char*);
extern int strcmp(const char*, const char*);
extern int strncmp(const char*, const char*, size_t);
extern int atoi(const char*);
extern void exit(int);
extern char* getcwd(char*, size_t);
typedef struct actions* posix_spawn_file_actions_t;
extern int posix_spawn(int*, const char*, const posix_spawn_file_actions_t*, const void*, char* const*, char* const*);
extern int posix_spawn_file_actions_init(posix_spawn_file_actions_t*), posix_spawn_file_actions_destroy(posix_spawn_file_actions_t*);
extern int posix_spawn_file_actions_adddup2(posix_spawn_file_actions_t*, int, int), posix_spawn_file_actions_addclose(posix_spawn_file_actions_t*, int);
extern int execl(const char*, const char*, ...);
extern int pipe(int*), close(int), waitpid(int, int*, int), kill(int, int);
extern long write(int, const void*, size_t);
extern FILE* fdopen(int, const char*);
extern int fclose(FILE*);

// The kernel's argument block is not read by __libc_init here (the host gives the arguments).
typedef struct {
  void (**preinit_array)(void);
  void (**init_array)(void);
  void (**fini_array)(void);
} structors_array_t;
extern void __libc_init(void* raw_args, void (*onexit)(void), int (*slingshot)(int, char**, char**),
                        structors_array_t const* const structors) __attribute__((noreturn));

int main(int argc, char** argv, char** envp);

static int constructed;
__attribute__((constructor)) static void construct(void) { constructed = 7; }

// The destructors __libc_init registers: crtbegin's __FINI_ARRAY__ layout, -1 first, null last.
static void finish(void) {
  printf("fini\n");
  fflush(stdout);
}
static void (*fini_list[])(void) = {(void (*)(void))-1, finish, NULL};

__attribute__((used)) static void _start_main(void* raw_args) {
  structors_array_t array = {NULL, NULL, fini_list};
  __libc_init(raw_args, NULL, &main, &array);
}

#if defined(__aarch64__)
__asm__(".text; .global _start; .type _start,%function; _start:"
        " mov x29, #0; mov x30, #0; mov x0, sp; b _start_main; .size _start, .-_start");
#elif defined(__x86_64__)
__asm__(".text; .global _start; .type _start,%function; _start:"
        " xorl %ebp, %ebp; movq %rsp, %rdi; andq $~0xf, %rsp; callq _start_main; hlt; .size _start, .-_start");
#endif

// The first line of a second copy of this program, spoken to by two pipes, and how it ended: by its
// exit status, or by a signal for `sig`.
static int child(const char* self, int sig, char* text, int size) {
  char* const args[] = {"echo", "enfant", NULL};
  char* const environment[] = {"AA_EXEC_TEST=du parent", NULL};
  int in[2], out[2], pid = 0, status = -1;
  posix_spawn_file_actions_t actions;
  text[0] = 0;
  if (pipe(in) || pipe(out) || posix_spawn_file_actions_init(&actions)) return -2;
  posix_spawn_file_actions_adddup2(&actions, in[0], 0);
  posix_spawn_file_actions_adddup2(&actions, out[1], 1);
  posix_spawn_file_actions_addclose(&actions, in[1]);
  const int error = posix_spawn(&pid, self, &actions, NULL, args, environment);
  posix_spawn_file_actions_destroy(&actions);
  close(in[0]), close(out[1]);
  if (error) return -3;
  FILE* answers = fdopen(out[0], "r");
  if (!fgets(text, size, answers)) text[0] = 0;
  text[strlen(text) ? strlen(text) - 1 : 0] = 0;
  if (sig) kill(pid, sig);
  else if (write(in[1], "quit 6\n", 7) != 7) return -4;
  if (waitpid(pid, &status, 0) != pid) return -5;
  close(in[1]);
  fclose(answers);
  return status;
}

int main(int argc, char** argv, char** envp) {
  (void)envp;
  const char* abi =
#if defined(__aarch64__)
      "arm64";
#else
      "x86_64";
#endif
  printf("prêt %s argc=%d argv1=%s constructeur=%d env=%s\n", abi, argc, argc > 1 ? argv[1] : "-", constructed,
         getenv("AA_EXEC_TEST") ? getenv("AA_EXEC_TEST") : "(absent)");
  fflush(stdout);
  char line[256];
  while (fgets(line, sizeof line, stdin)) {
    size_t n = strlen(line);
    while (n > 0 && (line[n - 1] == '\n' || line[n - 1] == '\r')) line[--n] = 0;
    if (strncmp(line, "quit ", 5) == 0) {
      fprintf(stderr, "au revoir sur stderr\n");
      return atoi(line + 5);
    }
    if (strcmp(line, "exit") == 0) exit(3);
    if (strcmp(line, "cwd") == 0) {
      char cwd[256];
      printf("= %s\n\n", getcwd(cwd, sizeof cwd) ? cwd : "?");
      fflush(stdout);
      continue;
    }
    if (strcmp(line, "enfant") == 0 || strcmp(line, "enfant tué") == 0) {
      char text[128];
      const int status = child(argv[0], n > 6 ? 15 : 0, text, sizeof text);
      printf("= %s ; état 0x%x\n\n", text, status);
      fflush(stdout);
      continue;
    }
    if (strcmp(line, "faute") == 0) *(volatile int*)0x1230 = 1;
    if (strcmp(line, "remplace") == 0) execl(argv[0], argv[0], "un autre", (char*)NULL);
    for (size_t i = 0; i < n; ++i) line[i] = (char)toupper((unsigned char)line[i]);
    printf("= %s\n\n", line);  // a GTP answer: "=", the result, an empty line
    fflush(stdout);
  }
  return 9;  // end of input
}
