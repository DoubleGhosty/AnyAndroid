// Link-time stand-in of bionic's libc.so for exec_echo.c (an executable must find its imports in
// a shared object to link): it gives exec_echo its DT_NEEDED libc.so and is never loaded (the
// bionic shims stand for libc.so). Only the names matter.
void __libc_init(void) {}
void __stack_chk_fail(void) {}
void fgets(void) {}
void printf(void) {}
void fprintf(void) {}
void fflush(void) {}
void getenv(void) {}
void toupper(void) {}
void strlen(void) {}
void strcmp(void) {}
void strncmp(void) {}
void atoi(void) {}
void exit(void) {}
void getcwd(void) {}
void* stdin;
void* stdout;
void* stderr;
void pipe(void) {}
void close(void) {}
void write(void) {}
void kill(void) {}
void waitpid(void) {}
void fdopen(void) {}
void fclose(void) {}
void posix_spawn(void) {}
void posix_spawn_file_actions_init(void) {}
void posix_spawn_file_actions_destroy(void) {}
void posix_spawn_file_actions_adddup2(void) {}
void posix_spawn_file_actions_addclose(void) {}
void execl(void) {}
