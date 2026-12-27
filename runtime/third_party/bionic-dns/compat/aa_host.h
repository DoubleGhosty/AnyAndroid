/* What the sources of this directory need of bionic, on the host (MinGW): included before each of them.
 * Linux's constants and structures, and the functions of the C library that reach the application (sockets,
 * streams, errno, environment), which runtime/bionic/resolver.cpp gives (aa_dns_*). The other headers of
 * this directory only stand for those that MinGW lacks. */
#pragma once
#define _GNU_SOURCE 1
#define _POSIX_THREAD_SAFE_FUNCTIONS 1
#include <assert.h>
#include <ctype.h>
#include <errno.h>
#include <fcntl.h>
#include <limits.h>
#include <math.h>
#include <pthread.h>
#include <signal.h>
#include <stdarg.h>
#include <stdbool.h>
#include <stddef.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <strings.h>
#include <sys/param.h>
#include <sys/time.h>
#include <sys/types.h>
#include <time.h>
#include <unistd.h>

#ifdef __cplusplus
extern "C" {
#define __BEGIN_DECLS extern "C" {
#define __END_DECLS }
#else
#define __BEGIN_DECLS
#define __END_DECLS
#endif

/* bionic's sys/cdefs.h, and what netbsd-compat.h and openbsd-compat.h add. */
#define __BIONIC__ 1
#define __BIONIC_AVAILABILITY_GUARD(level) 1
#define __INTRODUCED_IN(level)
#define __LIBC_HIDDEN__
#define __P(arguments) arguments
#define __RCSID(id)
#define __printflike(format, first) __attribute__((__format__(__printf__, format, first)))
#undef __unused
#define __unused __attribute__((__unused__))
#define _Nonnull
#define _Nullable
#define _DIAGASSERT(condition)
#define __UNCONST(p) ((void*)(uintptr_t)(const void*)(p))
#define __arraycount(a) (sizeof(a) / sizeof(a[0]))
#define DEF_STRONG(symbol) struct aa_unused_##symbol
#define WRAP(function) function
#undef MIN
#define MIN(a, b) ((a) < (b) ? (a) : (b))
#define ISC_FORMAT_PRINTF(format, first) __attribute__((__format__(__printf__, format, first)))
#define ISC_SOCKLEN_T socklen_t
#define _LIBC 1
/* The hooks of a resolver state are the application's functions (resolv_private.h). */
#define res_send_qhook __attribute__((sysv_abi)) res_send_qhook
#define res_send_rhook __attribute__((sysv_abi)) res_send_rhook

typedef unsigned char u_char;
typedef unsigned short u_short;
typedef unsigned int u_int;
typedef uint64_t u_long; /* 64 bits, as in the calls of the application */
typedef uint8_t u_int8_t;
typedef uint16_t u_int16_t;
typedef uint32_t u_int32_t;
typedef uint32_t uid_t;
typedef uint32_t socklen_t;
typedef uint32_t in_addr_t;
typedef int64_t suseconds_t;
typedef uint16_t sa_family_t;

#undef errno
int* aa_dns_errno(void);
#define errno (*aa_dns_errno())
#undef EAGAIN
#undef EINTR
#undef EINVAL
#undef ENOENT
#undef ENOSPC
#undef ERANGE
#undef ESRCH
#undef ENOTSUP
#undef EPROTO
#undef EMSGSIZE
#undef EPROTONOSUPPORT
#undef EPFNOSUPPORT
#undef EAFNOSUPPORT
#undef ECONNRESET
#undef ETIMEDOUT
#undef ECONNREFUSED
#undef EINPROGRESS
#define ENOENT 2
#define ESRCH 3
#define EINTR 4
#define EAGAIN 11
#define EINVAL 22
#define ENOSPC 28
#define ERANGE 34
#define EPROTO 71
#define ENOTUNIQ 76
#define EMSGSIZE 90
#define EPROTONOSUPPORT 93
#define ENOTSUP 95
#define EPFNOSUPPORT 96
#define EAFNOSUPPORT 97
#define ECONNRESET 104
#define ETIMEDOUT 110
#define ECONNREFUSED 111
#define EINPROGRESS 115

/* Sockets. */
enum { AF_UNSPEC = 0, AF_INET = 2, AF_INET6 = 10, SOCK_STREAM = 1, SOCK_DGRAM = 2, SOCK_CLOEXEC = 02000000 };
enum { SOL_SOCKET = 1, SO_ERROR = 4, SO_MARK = 36, POLLIN = 1, POLLOUT = 4, POLLERR = 8, IF_NAMESIZE = 16 };
enum { INET_ADDRSTRLEN = 16, INET6_ADDRSTRLEN = 46, IN_LOOPBACKNET = 127 };
#define PF_UNSPEC AF_UNSPEC
#define INADDR_ANY ((in_addr_t)0)
#undef F_GETFL
#undef F_SETFL
#undef O_NONBLOCK
#define F_GETFL 3
#define F_SETFL 4
#define O_NONBLOCK 04000

struct in_addr {
  in_addr_t s_addr;
};
struct in6_addr {
  union {
    uint8_t u6_addr8[16];
    uint16_t u6_addr16[8];
    uint32_t u6_addr32[4];
  } in6_u;
};
#define s6_addr in6_u.u6_addr8
#define IN6ADDR_ANY_INIT {{{0}}}
#define IN6_IS_ADDR_UNSPECIFIED(a) \
  (((a)->in6_u.u6_addr32[0] | (a)->in6_u.u6_addr32[1] | (a)->in6_u.u6_addr32[2] | (a)->in6_u.u6_addr32[3]) == 0)
#define IN6_ARE_ADDR_EQUAL(a, b) (memcmp((a), (b), sizeof(struct in6_addr)) == 0)
struct sockaddr {
  sa_family_t sa_family;
  char sa_data[14];
};
struct sockaddr_in {
  sa_family_t sin_family;
  uint16_t sin_port;
  struct in_addr sin_addr;
  unsigned char sin_zero[8];
};
struct sockaddr_in6 {
  sa_family_t sin6_family;
  uint16_t sin6_port;
  uint32_t sin6_flowinfo;
  struct in6_addr sin6_addr;
  uint32_t sin6_scope_id;
};
struct sockaddr_storage {
  sa_family_t ss_family;
  uint64_t ss_data[15];
};
struct sockaddr_un {
  sa_family_t sun_family;
  char sun_path[108];
};
struct iovec {
  void* iov_base;
  size_t iov_len;
};
struct pollfd {
  int fd;
  short events, revents;
};

typedef struct {
  uint64_t bits[16];
} fd_set;
#define FD_SETSIZE 1024

#define htons(x) __builtin_bswap16(x)
#define ntohs(x) __builtin_bswap16(x)
#define htonl(x) __builtin_bswap32(x)
#define ntohl(x) __builtin_bswap32(x)

int aa_dns_socket(int family, int type, int protocol);
int aa_dns_bind(int fd, const struct sockaddr* address, socklen_t length);
int aa_dns_connect(int fd, const struct sockaddr* address, socklen_t length);
int aa_dns_getpeername(int fd, struct sockaddr* address, socklen_t* length);
int aa_dns_getsockopt(int fd, int level, int option, void* value, socklen_t* length);
int aa_dns_setsockopt(int fd, int level, int option, const void* value, socklen_t length);
int64_t aa_dns_send(int fd, const void* data, size_t length, int flags);
int64_t aa_dns_recvfrom(int fd, void* data, size_t length, int flags, struct sockaddr* from, socklen_t* from_length);
int64_t aa_dns_read(int fd, void* data, size_t length);
int64_t aa_dns_writev(int fd, const struct iovec* parts, int count);
int aa_dns_poll(struct pollfd* fds, uint64_t count, int64_t seconds, int64_t nanoseconds);
int aa_dns_fcntl(int fd, int command, int argument);
int aa_dns_close(int fd);
const char* aa_dns_inet_ntop(int family, const void* address, char* text, socklen_t size);
char* inet_nsap_ntoa(int length, const unsigned char* binary, char* text);
unsigned inet_nsap_addr(const char* text, unsigned char* binary, int size);
int aa_dns_gethostname(char* name, size_t size);
char* aa_dns_getenv(const char* name);
const char* aa_dns_strerror(int error);
void aa_dns_random(void* data, size_t size);
int aa_dns_gettid(void);
#define socket aa_dns_socket
#define bind aa_dns_bind
#define __connect aa_dns_connect
#define getpeername aa_dns_getpeername
#define getsockopt aa_dns_getsockopt
#define setsockopt aa_dns_setsockopt
#define send aa_dns_send
#define recvfrom aa_dns_recvfrom
#define read aa_dns_read
#define writev aa_dns_writev
#define ppoll(fds, count, timeout, mask) aa_dns_poll(fds, count, (timeout)->tv_sec, (timeout)->tv_nsec)
#define fcntl aa_dns_fcntl
#define close aa_dns_close
#define fchown(fd, user, group) ((void)0)
#define inet_ntop aa_dns_inet_ntop
#define gethostname aa_dns_gethostname
#define getenv aa_dns_getenv
#define strerror aa_dns_strerror
#define gettid aa_dns_gettid
#define arc4random_buf aa_dns_random
#define getaddrinfo aa_dns_getaddrinfo
#define freeaddrinfo aa_dns_freeaddrinfo
#define getnameinfo aa_dns_getnameinfo
/* Winsock has functions of these names. */
#define getservbyname aa_dns_getservbyname
#define getservbyport aa_dns_getservbyport
static inline uint32_t arc4random(void) {
  uint32_t value;
  aa_dns_random(&value, sizeof value);
  return value;
}
static inline uint32_t arc4random_uniform(uint32_t bound) { return (uint32_t)(((uint64_t)arc4random() * bound) >> 32); }
static inline size_t strlcpy(char* to, const char* from, size_t size) {
  const size_t length = strlen(from);
  if (size) {
    const size_t copied = length < size ? length : size - 1;
    memcpy(to, from, copied);
    to[copied] = 0;
  }
  return length;
}

/* Streams: the application's. */
struct aa_dns_file;
#define FILE struct aa_dns_file
#undef stdout
#undef stderr
struct aa_dns_file* aa_dns_stream(int fd);
#define stdout aa_dns_stream(1)
#define stderr aa_dns_stream(2)
int aa_dns_fprintf(struct aa_dns_file* file, const char* format, ...) __printflike(2, 3);
int aa_dns_fclose(struct aa_dns_file* file);
#undef fprintf
#undef printf
#undef fputs
#undef putc
#undef fputc
#undef fclose
#define fprintf aa_dns_fprintf
#define fclose aa_dns_fclose
#define printf(...) aa_dns_fprintf(stdout, __VA_ARGS__)
#define fputs(text, file) aa_dns_fprintf(file, "%s", text)
#define putc(c, file) aa_dns_fprintf(file, "%c", c)
#define fputc putc

#ifdef __cplusplus
}
#endif
