// android/multinetwork.h of libandroid.so: the network of the process, of its names and of its sockets, the tags of
// sockets, and raw DNS queries. The process is network_process.h's: one network, 100, and its name servers. Expected
// results are android-17.0.0_r1's (NetdClient.cpp, BpfHandler.cpp, DnsProxyListener.cpp, res_send.cpp) and those of its
// own tests (NativeDnsAsyncTest.cpp). Each function returns 0, or the line of the first check that failed.
#include <stddef.h>
#include <stdint.h>

#define CHECK(c) do { if (!(c)) return __LINE__; } while (0)
enum { EPERM = 1, ENOENT = 2, ESRCH = 3, EBADF = 9, EINVAL = 22, ENOSYS = 38, ENONET = 64, ENOTSOCK = 88, EMSGSIZE = 90, EAFNOSUPPORT = 97, ETIMEDOUT = 110, ECONNREFUSED = 111 };
enum { AF_UNIX = 1, AF_INET = 2, AF_INET6 = 10, STREAM = 1, DATAGRAM = 2, SOL_SOCKET = 1, SO_TYPE = 3, SO_PROTOCOL = 38, SO_DOMAIN = 39 };
enum { NO_RETRY = 1, NO_CACHE_LOOKUP = 4, A = 1, TXT = 16 };
#define HANDLE(id) ((uint64_t)(id) << 32 | 0xcafed00d)
#define NETWORK HANDLE(100)
#define LOCAL_SERVERS 0x80000000u

struct pollfd { int fd; short events, revents; };
struct addrinfo { int flags, family, type, protocol; unsigned length; char* name; void* address; struct addrinfo* next; };

extern int* __errno(void);
#define errno (*__errno())
extern int socket(int, int, int), socketpair(int, int, int, int*), pipe(int*), dup(int), close(int), poll(struct pollfd*, unsigned long, int);
extern int getsockopt(int, int, int, void*, unsigned*), setenv(const char*, const char*, int), unsetenv(const char*), getuid(void);
extern int res_mkquery(int, const char*, int, int, const uint8_t*, int, const uint8_t*, uint8_t*, int);
extern int memcmp(const void*, const void*, size_t);
extern void* memset(void*, int, size_t);
extern void freeaddrinfo(struct addrinfo*);

extern int android_setsocknetwork(uint64_t, int), android_setprocnetwork(uint64_t), android_getprocnetwork(uint64_t*);
extern int android_setprocdns(uint64_t), android_getprocdns(uint64_t*);
extern int android_getaddrinfofornetwork(uint64_t, const char*, const char*, const struct addrinfo*, struct addrinfo**);
extern int android_tag_socket(int, uint32_t), android_tag_socket_with_uid(int, uint32_t, unsigned), android_untag_socket(int);
extern int32_t android_getnetworkblockedreason(int);
extern int android_res_nquery(uint64_t, const char*, int, int, uint32_t), android_res_nsend(uint64_t, const uint8_t*, size_t, uint32_t);
extern int android_res_nresult(int, int*, uint8_t*, size_t);
extern void android_res_cancel(int);

static int fails(int result, int error) {
  const int as_expected = result == -1 && errno == error;
  errno = 0;
  return as_expected;
}

int bindings(void) {
  uint64_t bound = 1;
  CHECK(android_getprocnetwork(&bound) == 0 && bound == 0);
  CHECK(android_getprocdns(&bound) == 0 && bound == NETWORK);  // the default network's
  CHECK(fails(android_getprocnetwork(NULL), EINVAL) && fails(android_getprocdns(NULL), EINVAL));
  CHECK(fails(android_setprocnetwork(100), EINVAL) && fails(android_setprocdns(NETWORK + 1), EINVAL) && fails(android_setsocknetwork(1, 0), EINVAL));
  CHECK(fails(android_setprocnetwork(HANDLE(7)), ENONET) && fails(android_setprocdns(HANDLE(7)), ENONET));
  CHECK(android_getprocnetwork(&bound) == 0 && bound == 0);
  CHECK(android_setprocnetwork(NETWORK) == 0 && android_getprocnetwork(&bound) == 0 && bound == NETWORK);
  CHECK(android_setprocdns(HANDLE(LOCAL_SERVERS | 100)) == 0 && android_getprocdns(&bound) == 0 && bound == HANDLE(LOCAL_SERVERS | 100));
  CHECK(android_getprocnetwork(&bound) == 0 && bound == NETWORK);
  CHECK(android_setprocnetwork(0) == 0 && android_getprocnetwork(&bound) == 0 && bound == 0);
  CHECK(android_setprocdns(0) == 0 && android_getprocdns(&bound) == 0 && bound == NETWORK);
  CHECK(setenv("ANDROID_DNS_MODE", "local", 1) == 0 && fails(android_getprocdns(&bound), ENOSYS) && unsetenv("ANDROID_DNS_MODE") == 0);

  const int s = socket(AF_INET, STREAM, 0), s6 = socket(AF_INET6, DATAGRAM, 0);
  int two[2], ends[2];
  CHECK(s >= 0 && s6 >= 0 && socketpair(AF_UNIX, STREAM, 0, two) == 0 && pipe(ends) == 0);
  CHECK(android_setsocknetwork(NETWORK, s) == 0 && android_setsocknetwork(NETWORK, s6) == 0 && android_setsocknetwork(0, s) == 0);
  CHECK(fails(android_setsocknetwork(HANDLE(7), s), ENONET) && fails(android_setsocknetwork(NETWORK, -1), EBADF));
  CHECK(fails(android_setsocknetwork(NETWORK, two[0]), EAFNOSUPPORT) && fails(android_setsocknetwork(NETWORK, ends[0]), ENOTSOCK));
  // What a socket says of itself, and a pipe does not.
  int value = 0;
  unsigned size = sizeof value;
  CHECK(getsockopt(s6, SOL_SOCKET, SO_DOMAIN, &value, &size) == 0 && value == AF_INET6 && getsockopt(s6, SOL_SOCKET, SO_TYPE, &value, &size) == 0 && value == DATAGRAM);
  CHECK(getsockopt(s6, SOL_SOCKET, SO_PROTOCOL, &value, &size) == 0 && value == 17 && getsockopt(s, SOL_SOCKET, SO_PROTOCOL, &value, &size) == 0 && value == 6);
  CHECK(getsockopt(two[1], SOL_SOCKET, SO_PROTOCOL, &value, &size) == 0 && value == 0 && fails(getsockopt(ends[1], SOL_SOCKET, SO_TYPE, &value, &size), ENOTSOCK));
  close(s), close(s6), close(two[0]), close(two[1]), close(ends[0]), close(ends[1]);
  return 0;
}

int tags(void) {
  const int s = socket(AF_INET, STREAM, 0), again = dup(s);
  int two[2], ends[2];
  CHECK(s >= 0 && again >= 0 && socketpair(AF_UNIX, STREAM, 0, two) == 0 && pipe(ends) == 0);
  CHECK(android_untag_socket(s) == -ENOENT);
  CHECK(android_tag_socket(s, 0x1234) == 0 && android_tag_socket(s, 5) == 0);
  CHECK(android_untag_socket(again) == 0 && android_untag_socket(s) == -ENOENT);  // the socket's, not the descriptor's
  CHECK(android_tag_socket_with_uid(s, 1, getuid()) == 0 && android_tag_socket_with_uid(s, 1, 1000) == -EPERM);
  CHECK(android_tag_socket(-1, 1) == -EBADF && android_tag_socket(two[0], 1) == -EAFNOSUPPORT && android_tag_socket(ends[0], 1) == -ENOTSOCK);
  CHECK(android_untag_socket(-1) == -EBADF && android_untag_socket(two[0]) == -ENOENT && android_untag_socket(ends[0]) == -ENOTSOCK);
  CHECK(android_getnetworkblockedreason(s) == 0 && android_getnetworkblockedreason(-1) == -EBADF && android_getnetworkblockedreason(ends[1]) == -ENOTSOCK);
  close(again), close(two[0]), close(two[1]), close(ends[0]), close(ends[1]);
  CHECK(close(s) == 0 && android_tag_socket(s, 1) == -EBADF);
  return 0;
}

int addresses(void) {
  struct addrinfo* found = NULL;
  const struct addrinfo hints = {4 /* AI_NUMERICHOST */, AF_INET, STREAM, 0, 0, NULL, NULL, NULL};
  CHECK(android_getaddrinfofornetwork(100, "127.0.0.1", "80", &hints, &found) == 11 && errno == EINVAL && !found);  // EAI_SYSTEM
  CHECK(android_getaddrinfofornetwork(NETWORK, "127.0.0.1", "80", &hints, &found) == 0 && found && found->family == AF_INET);
  freeaddrinfo(found);
  // netd falls back to the default network for one it does not know.
  CHECK(android_getaddrinfofornetwork(HANDLE(7), "127.0.0.1", "80", &hints, &found) == 0 && found);
  freeaddrinfo(found);
  return 0;
}

static uint8_t g_answer[8192];
static int g_code;
// The answer to come on `fd`: its length, with its code in g_code, or -errno. The descriptor is closed after it.
static int result(int fd) {
  struct pollfd wait = {fd, 1 /* POLLIN */, 0};
  g_code = -1;
  if (fd < 0 || poll(&wait, 1, 20000) != 1 || !(wait.revents & 1)) return -10000;
  const int length = android_res_nresult(fd, &g_code, g_answer, sizeof g_answer);
  return close(fd) == -1 && errno == EBADF ? length : -20000;
}
// Whether g_answer, of `length` bytes, ends with the address of ".test" names.
static int is_address(int length) { return length > 28 && g_code == 0 && !memcmp(g_answer + length - 4, "\300\0\2\7", 4); }

int queries(void) {
  uint8_t query[512];
  // Two at once, read in the other order.
  const int first = android_res_nquery(0, "first.test", 1, A, 0), second = android_res_nquery(NETWORK, "second.test", 1, A, 0);
  CHECK(is_address(result(second)) && g_answer[12] == 6 && g_answer[13] == 's');
  CHECK(is_address(result(first)) && g_answer[12] == 5 && g_answer[13] == 'f');
  CHECK(is_address(result(android_res_nquery(HANDLE(7), "unknown-network.test", 1, A, 0))));
  // The application's own message, and its number in the answer.
  const int made = res_mkquery(0, "small.test", 1, A, NULL, 0, NULL, query, sizeof query);
  CHECK(made == 28);
  query[0] = 0x12, query[1] = 0x34;
  const int length = result(android_res_nsend(0, query, made, NO_CACHE_LOOKUP));
  CHECK(is_address(length) && length == 44 && g_answer[0] == 0x12 && g_answer[1] == 0x34 && !memcmp(g_answer + 12, query + 12, 16));
  CHECK(result(android_res_nquery(0, "missing.test", 1, A, 0)) == 30 && g_code == 3);
  // Truncated: asked again through a stream. A stray answer is not taken.
  CHECK(result(android_res_nquery(0, "large.test", 1, TXT, 0)) == 28 + 4 * 213 && g_code == 0 && g_answer[7] == 4);
  CHECK(is_address(result(android_res_nquery(0, "stray.test", 1, A, 0))));
  // Servers that answer with a failure count as none that knows.
  CHECK(result(android_res_nquery(0, "broken.test", 1, A, 0)) == -ETIMEDOUT && g_code == -1);
  // Too small a buffer.
  int fd = android_res_nquery(0, "small.test", 1, A, 0);
  CHECK(fd >= 0 && android_res_nresult(fd, &g_code, g_answer, 20) == -EMSGSIZE && close(fd) == -1);
  // Given up.
  fd = android_res_nquery(0, "small.test", 1, A, 0);
  errno = 0;
  android_res_cancel(fd);
  CHECK(errno == 0 && close(fd) == -1);
  CHECK(android_res_nresult(-1, &g_code, g_answer, sizeof g_answer) == -EBADF);
  return 0;
}

int malformed_queries(void) {
  static uint8_t bytes[16384];
  static char label[80], domain[300];
  memset(label, 'g', 70), memset(domain, 'g', 255);
  CHECK(android_res_nquery(0, label, 1, A, 0) == -EMSGSIZE && android_res_nquery(0, domain, 1, A, 0) == -EMSGSIZE);
  CHECK(android_res_nquery(100, "small.test", 1, A, 0) == -ENONET && android_res_nsend(NETWORK + 1, bytes, 10, 0) == -ENONET);
  for (int value = 0; value < 256; value += 255) {
    memset(bytes, value, sizeof bytes);
    CHECK(result(android_res_nsend(0, bytes, 10, 0)) == -EINVAL && result(android_res_nsend(0, bytes, 500, 0)) == -EINVAL);
    CHECK(android_res_nsend(0, bytes, sizeof bytes, 0) == -EMSGSIZE && android_res_nsend(0, bytes, 5000, 0) == -EMSGSIZE);
  }
  // The command, in base 64, fits in 4096 bytes: 14 without the message.
  CHECK(android_res_nsend(0, bytes, 3061, 0) == -EMSGSIZE && result(android_res_nsend(0, bytes, 3060, 0)) == -EINVAL);
  CHECK(android_res_nsend(NETWORK, bytes, 3060, 10) == -EMSGSIZE && result(android_res_nsend(NETWORK, bytes, 3060, 2)) == -EINVAL);
  CHECK(result(android_res_nsend(0, bytes, 0, 0)) == -EINVAL);
  return 0;
}

int one_server(void) {
  CHECK(is_address(result(android_res_nquery(0, "small.test", 1, A, NO_RETRY))));
  CHECK(result(android_res_nquery(0, "broken.test", 1, A, NO_RETRY)) == -ETIMEDOUT);
  // The root.
  CHECK(is_address(result(android_res_nquery(0, "", 1, A, 0))));
  return 0;
}

int nobody_answers(void) {
  CHECK(result(android_res_nquery(0, "small.test", 1, A, 0)) == -ECONNREFUSED);
  return 0;
}

int no_server(void) {
  CHECK(result(android_res_nquery(0, "small.test", 1, A, 0)) == -ESRCH);
  return 0;
}

// Without android.permission.INTERNET.
int no_permission(void) {
  uint64_t bound = 0;
  int two[2];
  CHECK(fails(socket(AF_INET, STREAM, 0), EPERM) && fails(socket(AF_INET6, DATAGRAM, 0), EPERM));
  CHECK(socketpair(AF_UNIX, STREAM, 0, two) == 0 && close(two[0]) == 0 && close(two[1]) == 0);
  CHECK(android_res_nquery(0, "small.test", 1, A, 0) == -EPERM && fails(android_getprocdns(&bound), EPERM));
  CHECK(fails(android_setprocnetwork(NETWORK), EPERM) && fails(android_setprocnetwork(1), EINVAL) && android_setprocnetwork(0) == 0);
  CHECK(android_getprocnetwork(&bound) == 0 && bound == 0);
  return 0;
}
