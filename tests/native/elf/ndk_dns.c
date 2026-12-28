// The DNS resolver of libc and the lookups of netdb.h (resolver.cpp, netdb.cpp, test_bionic.cpp, test_arm64.cpp):
// names, texts and messages of arpa/nameser.h and resolv.h, queries to a server of this file (datagrams, then a
// stream when the answer is truncated), hosts, services, addresses. The test gives /system/etc/hosts. Expected
// results are bionic's (android-17.0.0_r1). Each function returns 0, or the line of the first check that failed.
#include <stdarg.h>
#include <stddef.h>
#include <stdint.h>

#define CHECK(c) do { if (!(c)) return __LINE__; } while (0)
enum { EPERM = 1, EACCES = 13, ENOSPC = 28, ERANGE = 34, EMSGSIZE = 90, EPFNOSUPPORT = 96, ECONNREFUSED = 111, EDESTADDRREQ = 89 };
enum { AF_UNSPEC = 0, AF_INET = 2, AF_INET6 = 10, STREAM = 1, DATAGRAM = 2 };
enum { A = 1, CNAME = 5, MX = 15, TXT = 16, AAAA = 28 };

struct res_sym { int number; const char *name, *humanname; };
struct ns_msg { const uint8_t *msg, *eom; uint16_t id, flags, counts[4]; const uint8_t* sections[4]; int section, number; const uint8_t* at; };
struct ns_rr { char name[1025]; uint16_t type, class; uint32_t ttl; uint16_t length; const uint8_t* data; };
struct sockaddr_in { uint16_t family, port; uint32_t address; char zero[8]; };
struct state { unsigned netid; int retrans, retry; unsigned long options; int count; struct sockaddr_in servers[4]; char rest[9448 - 92 - 4]; int end; };
struct hostent { char* name; char** aliases; int family, length; char** addresses; };
struct servent { char* name; char** aliases; int port; char* protocol; };
struct addrinfo { int flags, family, type, protocol; unsigned length; char* name; struct sockaddr_in* address; struct addrinfo* next; };
struct pollfd { int fd; short events, revents; };
struct ether { uint8_t octet[6]; };
struct in_addr { uint32_t s; };
struct method { const char* source; int (*callback)(void*, void*, va_list); void* data; };
struct source { const char* name; uint32_t flags; };
_Static_assert(sizeof(struct ns_msg) == 80 && sizeof(struct ns_rr) == 1048 && sizeof(struct state) == 9448, "bionic's layout");
_Static_assert(offsetof(struct state, options) == 16 && offsetof(struct state, servers) == 28, "bionic's layout");

extern int* __errno(void);
extern int* __get_h_errno(void);
#define errno (*__errno())
#define h_errno (*__get_h_errno())
extern int strcmp(const char*, const char*), memcmp(const void*, const void*, size_t);
extern void* memcpy(void*, const void*, size_t);
extern void* memset(void*, int, size_t);
extern size_t strlen(const char*);
extern int pthread_create(long*, const void*, void* (*)(void*), void*), pthread_join(long, void**);
extern int socket(int, int, int), bind(int, const void*, unsigned), listen(int, int), accept(int, void*, unsigned*), connect(int, const void*, unsigned), close(int);
extern int getsockname(int, void*, unsigned*), poll(struct pollfd*, unsigned long, int);
extern long send(int, const void*, size_t, int), recv(int, void*, size_t, int), sendto(int, const void*, size_t, int, const void*, unsigned), recvfrom(int, void*, size_t, int, void*, unsigned*);

extern int ns_name_pton(const char*, uint8_t*, size_t), ns_name_ntop(const uint8_t*, char*, size_t), ns_name_ntol(const uint8_t*, uint8_t*, size_t), ns_name_skip(const uint8_t**, const uint8_t*);
extern int ns_name_compress(const char*, uint8_t*, size_t, const uint8_t**, const uint8_t**), ns_name_uncompress(const uint8_t*, const uint8_t*, const uint8_t*, char*, size_t);
extern int ns_samename(const char*, const char*), ns_makecanon(const char*, char*, size_t), ns_format_ttl(unsigned long, char*, size_t);
extern unsigned ns_get16(const uint8_t*);
extern unsigned long ns_get32(const uint8_t*);
extern void ns_put16(unsigned, uint8_t*), ns_put32(unsigned long, uint8_t*);
extern int ns_initparse(const uint8_t*, int, struct ns_msg*), ns_parserr(struct ns_msg*, int, int, struct ns_rr*), ns_msg_getflag(struct ns_msg, int), ns_skiprr(const uint8_t*, const uint8_t*, int, int);
extern int ns_sprintrr(const struct ns_msg*, const struct ns_rr*, const char*, const char*, char*, size_t);
extern int __dn_comp(const char*, uint8_t*, int, uint8_t**, uint8_t**), dn_expand(const uint8_t*, const uint8_t*, const uint8_t*, char*, int), __dn_skipname(const uint8_t*, const uint8_t*), __dn_count_labels(const char*);
extern int __res_hnok(const char*), __res_ownok(const char*), __res_mailok(const char*), __res_dnok(const char*);
extern const struct res_sym __p_type_syms[], __p_class_syms[];
extern const char *__p_class(int), *__p_type(int), *__p_rcode(int), *__p_option(unsigned long), *__p_time(uint32_t), *__sym_ntop(const struct res_sym*, int, int*), *__sym_ntos(const struct res_sym*, int, int*), *hstrerror(int);
extern int __sym_ston(const struct res_sym*, const char*, int*);
extern char* __p_secstodate(unsigned long);
extern int __loc_aton(const char*, uint8_t*), __b64_ntop(const uint8_t*, size_t, char*, size_t), __b64_pton(const char*, uint8_t*, size_t);
extern const char* __loc_ntoa(const uint8_t*, char*, size_t);
extern unsigned inet_nsap_addr(const char*, uint8_t*, int);
extern char* inet_nsap_ntoa(int, const uint8_t*, char*);
extern int res_init(void), res_mkquery(int, const char*, int, int, const uint8_t*, int, const uint8_t*, uint8_t*, int), res_query(const char*, int, int, uint8_t*, int), res_search(const char*, int, int, uint8_t*, int);
extern int __res_ninit(struct state*), __res_nquery(struct state*, const char*, int, int, uint8_t*, int), __res_nsearch(struct state*, const char*, int, int, uint8_t*, int), __res_nsend(struct state*, const uint8_t*, int, uint8_t*, int);
extern void __res_nclose(struct state*), __res_close(void);
extern int __res_nameinquery(const char*, int, int, const uint8_t*, const uint8_t*), __res_queriesmatch(const uint8_t*, const uint8_t*, const uint8_t*, const uint8_t*);
typedef int (*query_hook)(struct sockaddr_in* const*, const uint8_t**, int*, uint8_t*, int, int*);
typedef int (*response_hook)(const struct sockaddr_in*, const uint8_t*, int, uint8_t*, int, int*);
extern void __res_send_setqhook(query_hook), __res_send_setrhook(response_hook);

extern struct servent *getservbyname(const char*, const char*), *getservbyport(int, const char*), *getservent(void);
extern void setservent(int), endservent(void), sethostent(int), endhostent(void);
extern struct hostent *gethostbyname(const char*), *gethostbyname2(const char*, int), *gethostbyaddr(const void*, unsigned, int), *gethostent(void);
extern int gethostbyname_r(const char*, struct hostent*, char*, size_t, struct hostent**, int*), gethostbyname2_r(const char*, int, struct hostent*, char*, size_t, struct hostent**, int*);
extern int gethostbyaddr_r(const void*, unsigned, int, struct hostent*, char*, size_t, struct hostent**, int*);
extern int getaddrinfo(const char*, const char*, const struct addrinfo*, struct addrinfo**), android_getaddrinfofornet(const char*, const char*, const struct addrinfo*, unsigned, unsigned, struct addrinfo**);
extern int getnameinfo(const void*, unsigned, char*, size_t, char*, size_t, int);
extern void freeaddrinfo(struct addrinfo*);
extern void *getprotobyname(const char*), *getprotobynumber(int), *getprotoent(void), *getnetbyname(const char*), *getnetbyaddr(uint32_t, int), *getnetent(void);
extern int nsdispatch(void*, const struct method*, const char*, const char*, const struct source*, ...);
extern struct ether *ether_aton(const char*), *ether_aton_r(const char*, struct ether*);
extern char *ether_ntoa(const struct ether*), *ether_ntoa_r(const struct ether*, char*);
extern uint32_t inet_addr(const char*), inet_network(const char*), inet_lnaof(struct in_addr), inet_netof(struct in_addr);
extern int inet_aton(const char*, struct in_addr*), bindresvport(int, struct sockaddr_in*);
extern struct in_addr inet_makeaddr(uint32_t, uint32_t);
extern const uint8_t in6addr_any[16], in6addr_loopback[16];
extern void* if_nameindex(void);
extern void if_freenameindex(void*);

static uint16_t swap(unsigned v) { return (uint16_t)(v << 8 | (v >> 8 & 0xff)); }
#define LOOPBACK 0x0100007fu  // 127.0.0.1

int names(void) {
  uint8_t wire[256], message[512];
  uint8_t* seen[8] = {message, NULL};
  const uint8_t* at;
  char text[256];
  CHECK(ns_name_pton("www.Example.com", wire, sizeof wire) == 0 && !memcmp(wire, "\3www\7Example\3com", 17));
  CHECK(ns_name_pton("example.com.", wire, sizeof wire) == 1);
  CHECK(ns_name_pton("a\\.b.c\\001", wire, sizeof wire) == 0 && !memcmp(wire, "\3a.b\2c\1", 8));
  CHECK(ns_name_ntop(wire, text, sizeof text) == 11 && !strcmp(text, "a\\.b.c\\001"));
  errno = 0;
  CHECK(ns_name_ntop(wire, text, 4) == -1 && errno == EMSGSIZE);
  errno = 0;
  CHECK(ns_name_pton("a..b", wire, sizeof wire) == -1 && errno == EMSGSIZE);
  CHECK(ns_name_pton("WWW.Example.com", wire, sizeof wire) == 0 && ns_name_ntol(wire, message, sizeof message) == 17 && !memcmp(message, "\3www\7example\3com", 17));
  at = wire;
  CHECK(ns_name_skip(&at, wire + sizeof wire) == 0 && at == wire + 17);

  memset(message, 0, sizeof message);
  CHECK(__dn_comp("www.example.com", message + 12, 100, seen, seen + 8) == 17);
  CHECK(__dn_comp("mail.example.com", message + 29, 100, seen, seen + 8) == 7 && !memcmp(message + 29, "\4mail\xc0\x10", 7));
  CHECK(dn_expand(message, message + 36, message + 29, text, sizeof text) == 7 && !strcmp(text, "mail.example.com"));
  CHECK(__dn_skipname(message + 29, message + 36) == 7 && __dn_skipname(message + 12, message + 20) == -1);
  CHECK(dn_expand(message, message + 36, message + 29, text, 5) == -1);
  CHECK(ns_name_uncompress(message, message + 36, message + 29, text, sizeof text) == 7 && !strcmp(text, "mail.example.com"));
  message[40] = 0xc0, message[41] = 40;  // a name that points to itself
  CHECK(dn_expand(message, message + 100, message + 40, text, sizeof text) == -1);

  CHECK(__dn_count_labels("www.example.com") == 3 && __dn_count_labels("*.a.b") == 2 && __dn_count_labels(".") == 1 && __dn_count_labels("a.b.") == 2);
  CHECK(ns_samename("WWW.example.com.", "www.example.com") == 1 && ns_samename("a.b", "a.c") == 0);
  CHECK(ns_makecanon("a.b", text, sizeof text) == 0 && !strcmp(text, "a.b."));
  errno = 0;
  CHECK(ns_makecanon("a.b", text, 4) == -1 && errno == EMSGSIZE);
  CHECK(__res_hnok("a-b.c_d.com") == 1 && __res_hnok("-a.com") == 0 && __res_hnok("a b") == 0);
  CHECK(__res_ownok("*.x.com") == 1 && __res_hnok("*.x.com") == 0 && __res_mailok("a\\.b.x.com") == 1 && __res_mailok("ab") == 0 && __res_dnok("a b") == 0);
  return 0;
}

int texts(void) {
  uint8_t bytes[32];
  char text[256];
  int known = 7;
  CHECK(!strcmp(__p_class(1), "IN") && !strcmp(__p_class(77), "CLASS77") && !strcmp(__p_type(AAAA), "AAAA") && !strcmp(__p_type(9999), "TYPE9999"));
  CHECK(!strcmp(__p_rcode(3), "NXDOMAIN") && !strcmp(__p_option(0x40), "recurs") && !strcmp(__p_option(0x40000000), "edns0") && !strcmp(__p_option(0x4000000), "?0x4000000?"));
  CHECK(!strcmp(__p_secstodate(0), "19700101000000") && !strcmp(__p_secstodate(951786123), "20000229010203"));
  CHECK(!strcmp(__p_time(90061), "1d1h1m1s") && !strcmp(__p_time(3600), "1H") && !strcmp(__p_time(0), "0S"));
  CHECK(ns_format_ttl(1209600, text, sizeof text) == 2 && !strcmp(text, "2W") && ns_format_ttl(90061, text, 4) == -1);
  CHECK(__sym_ston(__p_type_syms, "mx", &known) == MX && known == 1);
  __sym_ston(__p_type_syms, "none such", &known);
  CHECK(known == 0 && !strcmp(__sym_ntos(__p_class_syms, 1, &known), "IN") && known == 1 && !strcmp(__sym_ntop(__p_class_syms, 99, &known), "99") && known == 0);

  CHECK(__loc_aton("42 21 54.000 N 71 06 18.000 W -24m 30m", bytes) == 16);
  CHECK(!strcmp(__loc_ntoa(bytes, text, sizeof text), "42 21 54.000 N 71 06 18.000 W -24.00m 30.00m 10000.00m 10.00m"));
  CHECK(__b64_ntop((const uint8_t*)"hello", 5, text, sizeof text) == 8 && !strcmp(text, "aGVsbG8="));
  CHECK(__b64_ntop((const uint8_t*)"hello", 5, text, 7) == -1);
  CHECK(__b64_pton("aGVs bG8=", bytes, sizeof bytes) == 5 && !memcmp(bytes, "hello", 5) && __b64_pton("aGV", bytes, sizeof bytes) == -1);
  CHECK(inet_nsap_addr("0x47.0005.80", bytes, 10) == 4 && !memcmp(bytes, "\x47\0\5\x80", 4) && inet_nsap_addr("47", bytes, 10) == 0);
  CHECK(inet_nsap_ntoa(4, bytes, text) == text && !strcmp(text, "0x47.0005.80"));
  CHECK(!strcmp(hstrerror(1), "Unknown host") && !strcmp(hstrerror(-1), "Resolver internal error") && !strcmp(hstrerror(50), "Unknown resolver error"));
  return 0;
}

// The answer of this file's server to `query`: "small..." has an alias and two addresses, "large..." a text that does
// not fit a datagram, any other name does not exist.
static int answer(const uint8_t* query, int length, uint8_t* out, int stream) {
  int at = 12, i;
  while (query[at]) at += query[at] + 1;
  at += 5;
  if (at > length) return 0;
  memcpy(out, query, (size_t)at);
  out[2] = 0x81, out[3] = 0x80;  // an answer, recursion desired and available
  out[7] = out[9] = out[11] = 0;
  if (query[13] == 's') {
    static const uint8_t kRecords[] = {0xc0, 12, 0, CNAME, 0, 1, 0, 0, 1, 44, 0, 6, 3, 'b', 'o', 'x', 0xc0, 18, 0, 0, 0, A, 0, 1, 0, 0, 1, 44, 0, 4, 192, 0, 2, 1};
    static const uint8_t kSecond[] = {0xc0, 0, 0, A, 0, 1, 0, 1, 81, 128, 0, 4, 192, 0, 2, 2};
    const int name = at + 12;  // "box.test", in the alias
    memcpy(out + at, kRecords, sizeof kRecords);
    out[at + 18] = 0xc0, out[at + 19] = (uint8_t)name;
    at += sizeof kRecords;
    memcpy(out + at, kSecond, sizeof kSecond);
    out[at + 1] = (uint8_t)name;
    at += sizeof kSecond;
    out[7] = 3;
  } else if (query[13] == 'l') {
    if (!stream) {
      out[2] |= 2;  // truncated
    } else {
      static const uint8_t kText[] = {0xc0, 12, 0, TXT, 0, 1, 0, 0, 0, 60, 2, 91};  // three strings of 200 bytes
      memcpy(out + at, kText, sizeof kText);
      at += sizeof kText;
      for (i = 0; i < 3; ++i) {
        out[at] = 200;
        memset(out + at + 1, 'a' + i, 200);
        at += 201;
      }
      out[7] = 1;
    }
  } else {
    out[3] |= 3;  // NXDOMAIN
  }
  return at;
}

static int g_datagrams, g_streams, g_asked[2];
// The server's address, 127.x.y.z with this process's number: a port that one test closes is soon another's.
extern int getpid(void);
static unsigned here(void) { return 127 | (unsigned)getpid() << 8; }
static void* serve(void* unused) {
  static uint8_t query[1024], out[1024];
  (void)unused;
  for (;;) {
    struct pollfd fds[2] = {{g_datagrams, 1, 0}, {g_streams, 1, 0}};
    struct sockaddr_in from;
    unsigned size = sizeof from;
    if (poll(fds, 2, 10000) <= 0) return (void*)(long)__LINE__;
    if (fds[0].revents) {
      const int length = (int)recvfrom(g_datagrams, query, sizeof query, 0, &from, &size);
      if (length == 1) return NULL;  // the end
      if (length > 0) {
        g_asked[0]++;
        sendto(g_datagrams, out, (size_t)answer(query, length, out, 0), 0, &from, size);
      }
    }
    if (fds[1].revents) {
      const int fd = accept(g_streams, &from, &size);
      int have = 0;
      while (have < 2 || have < 2 + query[0] * 256 + query[1]) {
        const long n = recv(fd, query + have, sizeof query - (size_t)have, 0);
        if (n <= 0) return (void*)(long)__LINE__;
        have += (int)n;
      }
      const int length = answer(query + 2, have - 2, out + 2, 1);
      out[0] = (uint8_t)(length >> 8), out[1] = (uint8_t)length;
      g_asked[1]++;
      send(fd, out, (size_t)length + 2, 0);
      close(fd);
    }
  }
}

static int g_hooks[2];
static int before(struct sockaddr_in* const* to, const uint8_t** query, int* length, uint8_t* out, int size, int* used) {
  (void)out, (void)size, (void)used;
  g_hooks[0] += (*to)->address == here() && *length >= 12 && (*query)[5] == 1;
  return 0;  // res_goahead
}
static int after(const struct sockaddr_in* from, const uint8_t* query, int length, uint8_t* out, int size, int* used) {
  (void)size;
  g_hooks[1] += from->address == here() && length >= 12 && query[0] == out[0] && *used >= 12;
  return 3;  // res_done
}
// Gives the answer itself: nothing is sent.
static int instead(struct sockaddr_in* const* to, const uint8_t** query, int* length, uint8_t* out, int size, int* used) {
  (void)to, (void)size;
  *used = answer(*query, *length, out, 0);
  return 3;  // res_done
}

static struct state g_state;
int queries(void) {
  static uint8_t out[1024], query[512];
  static struct ns_msg message;
  static struct ns_rr record;
  static char text[1024];
  struct sockaddr_in address = {AF_INET, 0, here(), {0}};
  unsigned size = sizeof address;
  long thread;
  void* ended = (void*)1;
  // A port that is free for both. Windows gives them in turn, and may keep several hundred in a row for itself.
  for (int tries = 0;; ++tries) {
    CHECK(tries < 2000);
    address.port = 0;
    g_datagrams = socket(AF_INET, DATAGRAM, 0), g_streams = socket(AF_INET, STREAM, 0);
    CHECK(bind(g_streams, &address, sizeof address) == 0 && getsockname(g_streams, &address, &size) == 0 && address.port);
    if (bind(g_datagrams, &address, sizeof address) == 0) break;
    close(g_streams), close(g_datagrams);
  }
  CHECK(listen(g_streams, 4) == 0);
  CHECK(pthread_create(&thread, NULL, serve, NULL) == 0);

  CHECK(__res_ninit(&g_state) == 0 && g_state.retry == 2 && g_state.retrans == 5 && (g_state.options & 0x2c1) == 0x2c1);
  g_state.servers[0] = address;
  g_state.count = 1;
  *(query_hook*)((char*)&g_state + 504) = before;
  *(response_hook*)((char*)&g_state + 512) = after;
  const int length = __res_nquery(&g_state, "small.test", 1, A, out, sizeof out);
  CHECK(length > 60 && g_asked[0] == 1 && g_hooks[0] == 1 && g_hooks[1] == 1);
  CHECK(ns_initparse(out, length, &message) == 0 && message.counts[0] == 1 && message.counts[1] == 3 && message.counts[2] == 0);
  CHECK(ns_msg_getflag(message, 0) == 1 && ns_msg_getflag(message, 4) == 1 && ns_msg_getflag(message, 9) == 0);  // qr, rd, rcode
  CHECK(ns_parserr(&message, 0, 0, &record) == 0 && !strcmp(record.name, "small.test") && record.type == A && record.class == 1 && record.length == 0);
  CHECK(ns_parserr(&message, 1, 0, &record) == 0 && record.type == CNAME && ns_sprintrr(&message, &record, NULL, NULL, text, sizeof text) > 0);
  CHECK(!strcmp(text, "small.test.\t\t5M IN CNAME\tbox.test."));
  CHECK(ns_parserr(&message, 1, 2, &record) == 0 && !strcmp(record.name, "box.test") && record.type == A && record.ttl == 86400 && record.length == 4 && !memcmp(record.data, "\300\0\2\2", 4));
  CHECK(ns_sprintrr(&message, &record, NULL, "test", text, sizeof text) == (int)strlen(text) && !strcmp(text, "box\t\t\t1D IN A\t\t192.0.2.2"));
  errno = 0;
  CHECK(ns_parserr(&message, 1, 3, &record) == -1 && errno == 19);  // ENODEV
  CHECK(ns_initparse(out, length - 1, &message) == -1);

  // Truncated: asked again through a stream.
  const int large = __res_nquery(&g_state, "large.test", 1, TXT, out, sizeof out);
  CHECK(large > 600 && g_asked[0] == 2 && g_asked[1] == 1 && ns_initparse(out, large, &message) == 0 && ns_parserr(&message, 1, 0, &record) == 0);
  CHECK(record.type == TXT && record.length == 603 && record.data[0] == 200 && record.data[1] == 'a' && record.data[602] == 'c');

  CHECK(__res_nquery(&g_state, "missing.test", 1, A, out, sizeof out) == -1 && h_errno == 1);  // HOST_NOT_FOUND
  CHECK(__res_nsearch(&g_state, "small.test", 1, A, out, sizeof out) == length);

  // A message made apart.
  const int made = res_mkquery(0, "small.test", 1, A, NULL, 0, NULL, query, sizeof query);
  CHECK(made == 28 && query[2] == 1 && ns_get16(query + 4) == 1 && ns_get16(query + 24) == A);
  CHECK(ns_skiprr(query + 12, query + made, 0, 1) == 16);
  CHECK(__res_nsend(&g_state, query, made, out, sizeof out) == length && out[0] == query[0] && out[1] == query[1]);
  CHECK(__res_queriesmatch(query, query + made, out, out + length) == 1 && __res_nameinquery("SMALL.test", A, 1, out, out + length) == 1 && __res_nameinquery("other.test", A, 1, out, out + length) == 0);
  ns_put16(0x1234, query), ns_put32(0x56789abc, query + 2);
  CHECK(!memcmp(query, "\x12\x34\x56\x78\x9a\xbc", 6) && ns_get32(query + 2) == 0x56789abc);
  __res_nclose(&g_state);

  // The end, then nobody: refused. Windows does not always say it (nor does Linux, past icmp_ratelimit): asked again then.
  const int fd = socket(AF_INET, DATAGRAM, 0);
  CHECK(connect(fd, &address, sizeof address) == 0 && send(fd, "x", 1, 0) == 1 && pthread_join(thread, &ended) == 0 && ended == NULL);
  close(g_datagrams), close(g_streams);
  struct pollfd wait = {fd, 1, 0};
  int refused = 0;
  for (int tries = 0; !refused && tries < 50; ++tries) {
    errno = 0;
    if (send(fd, "x", 1, 0) == -1) refused = errno == ECONNREFUSED;  // what became of the one before, said late
    else if (poll(&wait, 1, 200) == 1) refused = recv(fd, query, sizeof query, 0) == -1 && errno == ECONNREFUSED;
    else continue;
    CHECK(refused);
  }
  CHECK(refused);
  while (poll(&wait, 1, 0) == 1) recv(fd, query, sizeof query, 0);
  g_state.retry = g_state.retrans = 1;
  for (int tries = 0;; ++tries) {
    errno = 0;
    CHECK(tries < 10 && __res_nquery(&g_state, "small.test", 1, A, out, sizeof out) == -1 && h_errno == 2);  // TRY_AGAIN
    if (errno == ECONNREFUSED) break;
  }
  // connect(AF_UNSPEC): no peer any more.
  const struct sockaddr_in none = {AF_UNSPEC, 0, 0, {0}};
  CHECK(connect(fd, &none, sizeof none) == 0);
  errno = 0;
  CHECK(send(fd, "x", 1, 0) == -1 && errno == EDESTADDRREQ && close(fd) == 0);
  return 0;
}

int thread_state(void) {
  static uint8_t out[1024];
  CHECK(res_init() == 0);
  __res_send_setqhook(instead);
  const int length = res_query("small.test", 1, A, out, sizeof out);
  CHECK(length > 60 && ns_get16(out + 6) == 3 && res_search("small", 1, A, out, sizeof out) > 40);
  CHECK(res_query("other.test", 1, A, out, sizeof out) == -1 && h_errno == 1);
  __res_send_setqhook(NULL);
  // Without it: an application knows no server, only this machine's port 53.
  __res_close();
  return 0;
}

int unnamed_address(void) {  // 0.0.0.0 is this machine
  struct sockaddr_in address = {AF_INET, 0, 0, {0}};
  unsigned size = sizeof address;
  char byte = 0;
  const int server = socket(AF_INET, STREAM, 0), client = socket(AF_INET, STREAM, 0);
  CHECK(bind(server, &address, sizeof address) == 0 && listen(server, 1) == 0 && getsockname(server, &address, &size) == 0 && address.address == 0);
  CHECK(connect(client, &address, sizeof address) == 0);
  const int peer = accept(server, NULL, NULL);
  CHECK(peer >= 0 && send(client, "y", 1, 0) == 1 && recv(peer, &byte, 1, 0) == 1 && byte == 'y');
  CHECK(close(peer) == 0 && close(client) == 0 && close(server) == 0);
  // The ports below 1024 are not an application's.
  const int fd = socket(AF_INET, STREAM, 0);
  address = (struct sockaddr_in){AF_INET, swap(80), LOOPBACK, {0}};
  errno = 0;
  CHECK(bind(fd, &address, sizeof address) == -1 && errno == EACCES);
  errno = 0;
  CHECK(bindresvport(fd, NULL) == -1 && errno == EACCES);
  address.family = AF_INET6;
  errno = 0;
  CHECK(bindresvport(fd, &address) == -1 && errno == EPFNOSUPPORT && close(fd) == 0);
  return 0;
}

int hosts(void) {
  struct hostent host, *found = &host;
  char buffer[512];
  int error = 7;
  struct hostent* h = gethostbyname("BOX.test");
  CHECK(h && !strcmp(h->name, "box.test") && !strcmp(h->aliases[0], "box") && !strcmp(h->aliases[1], "crate") && !h->aliases[2]);
  CHECK(h->family == AF_INET && h->length == 4 && !memcmp(h->addresses[0], "\300\0\2\7", 4) && !memcmp(h->addresses[1], "\300\0\2\10", 4) && !h->addresses[2]);
  h = gethostbyname("crate");
  CHECK(h && !strcmp(h->name, "box.test") && h->addresses[0] && !h->addresses[1]);
  h = gethostbyname2("ip6-localhost", AF_INET6);
  CHECK(h && h->family == AF_INET6 && h->length == 16 && !memcmp(h->addresses[0], in6addr_loopback, 16));
  h = gethostbyname("192.0.2.9");
  CHECK(h && !strcmp(h->name, "192.0.2.9") && !h->aliases[0] && !memcmp(h->addresses[0], "\300\0\2\11", 4));
  CHECK(!gethostbyname("no such name") && h_errno == 1 && !gethostbyname("1.2.3.999") && h_errno == 1);

  CHECK(gethostbyname_r("localhost", &host, buffer, sizeof buffer, &found, &error) == 0 && found == &host && error == 0 && !strcmp(host.name, "localhost"));
  CHECK((char*)host.name >= buffer && (char*)host.addresses < buffer + sizeof buffer && *(uint32_t*)host.addresses[0] == LOOPBACK);
  errno = 0;
  CHECK(gethostbyname_r("localhost", &host, buffer, 16, &found, &error) == ERANGE && !found && error == -1 && errno == ERANGE);
  found = &host;
  CHECK(gethostbyname2_r("no such name", AF_INET, &host, buffer, sizeof buffer, &found, &error) == 0 && !found && error == 1);
  const uint32_t box = 0x070200c0;
  CHECK(gethostbyaddr_r(&box, 4, AF_INET, &host, buffer, sizeof buffer, &found, &error) == 0 && found && !strcmp(host.name, "box.test") && *(uint32_t*)host.addresses[0] == box);
  const uint8_t mapped[16] = {0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0xff, 0xff, 127, 0, 0, 1};
  h = gethostbyaddr(mapped, 16, AF_INET6);
  CHECK(h && !strcmp(h->name, "localhost") && h->family == AF_INET);
  CHECK(!gethostbyaddr("\xfe\x80\0\0\0\0\0\0\0\0\0\0\0\0\0\1", 16, AF_INET6) && h_errno == 1);

  sethostent(0);
  CHECK((h = gethostent()) && !strcmp(h->name, "localhost") && (h = gethostent()) && h->family == AF_INET6);
  CHECK((h = gethostent()) && !strcmp(h->aliases[1], "crate") && (h = gethostent()) && !h->aliases[0] && !gethostent());
  sethostent(1);
  CHECK((h = gethostent()) && !strcmp(h->name, "localhost"));
  endhostent();

  struct addrinfo* list = NULL;
  const struct addrinfo hints = {0, AF_INET, STREAM, 0, 0, NULL, NULL, NULL};
  CHECK(getaddrinfo("box", "80", &hints, &list) == 0 && list && list->address->address == box && list->address->port == swap(80) && !list->next);
  freeaddrinfo(list);
  CHECK(android_getaddrinfofornet("localhost", NULL, &hints, 0, 0, &list) == 0 && list->address->address == LOOPBACK);
  freeaddrinfo(list);
  const struct sockaddr_in local = {AF_INET, swap(80), LOOPBACK, {0}};
  CHECK(getnameinfo(&local, sizeof local, buffer, sizeof buffer, NULL, 0, 0) == 0 && !strcmp(buffer, "localhost"));
  return 0;
}

int services(void) {
  struct servent* s = getservbyname("http", "tcp");
  CHECK(s && s->port == swap(80) && !strcmp(s->protocol, "tcp") && !strcmp(s->aliases[0], "www") && !s->aliases[1]);
  CHECK((s = getservbyport(swap(443), "tcp")) && !strcmp(s->name, "https"));
  CHECK(!getservbyname("none such", NULL) && !getservbyport(swap(1), "udp"));
  setservent(0);
  CHECK((s = getservent()) && !strcmp(s->name, "tcpmux") && s->port == swap(1));
  int count = 1;
  while (getservent()) ++count;
  CHECK(count > 300);
  endservent();
  CHECK(!getprotobyname("tcp") && !getprotobynumber(6) && !getprotoent() && !getnetbyname("loopback") && !getnetbyaddr(127, AF_INET) && !getnetent());
  return 0;
}

static int g_dispatched;
static int by_file(void* result, void* data, va_list ap) {
  const char* name = va_arg(ap, const char*);
  const int number = va_arg(ap, int);
  const long wide = va_arg(ap, long), last = va_arg(ap, long);
  g_dispatched += *(int*)data;
  if (strcmp(name, "name") || number != -42 || wide != 1L << 40) return 2;
  *(long*)result = last;
  return *(int*)data == 1 ? 4 : 1;  // the first source has no such entry
}
int dispatch(void) {
  static int first = 1, second = 10;
  const struct method methods[] = {{"files", by_file, &first}, {"DNS", by_file, &second}, {NULL, NULL, NULL}};
  const struct source sources[] = {{"files", 1}, {"unknown", 1}, {"dns", 1}, {"files", 1}, {NULL, 0}};
  long result = 0;
  CHECK(nsdispatch(&result, methods, "hosts", "gethostbyname", sources, "name", -42, 1L << 40, 77L) == 1 && result == 77 && g_dispatched == 11);
  CHECK(nsdispatch(&result, NULL, "hosts", "gethostbyname", sources) == 4 && nsdispatch(&result, methods, NULL, "x", sources) == 2);
  return 0;
}

int addresses(void) {
  struct ether e;
  struct in_addr in;
  char text[18];
  CHECK(ether_aton_r("0:1a:FF:3:04:5", &e) == &e && !memcmp(&e, "\0\x1a\xff\3\4\5", 6) && ether_ntoa_r(&e, text) == text && !strcmp(text, "00:1a:ff:03:04:05"));
  CHECK(!ether_aton_r("0:1:2:3:4", &e) && !ether_aton("0:1:2:3:4:100") && !ether_aton("0:1:2:3:4:5x") && !strcmp(ether_ntoa(ether_aton("1:2:3:4:5:6")), "01:02:03:04:05:06"));
  errno = 7;
  CHECK(inet_aton("127.1", &in) == 1 && in.s == LOOPBACK && inet_aton("0x7f.0.01", &in) == 1 && in.s == LOOPBACK && inet_aton("010.0.0.1", &in) == 1 && in.s == 0x01000008);
  CHECK(inet_aton("2130706433", &in) == 1 && in.s == LOOPBACK && !inet_aton("4294967296", &in) && !inet_aton("1.256.1", &in) && !inet_aton("256.1", &in));
  CHECK(!inet_aton("1.2.3.4x", &in) && !inet_aton("1.2.3.4.5", &in) && !inet_aton("", &in) && !inet_aton("1.2.", &in) && errno == 7);
  CHECK(inet_addr("1.2.3.4") == 0x04030201 && inet_addr("x") == 0xffffffff && inet_network("1.2.3.4") == 0x01020304);
  const struct in_addr a = {0x0403020a}, b = {0x040310ac}, c = {0x0403a8c0};  // 10.2.3.4, 172.16.3.4, 192.168.3.4
  CHECK(inet_lnaof(a) == 0x020304 && inet_netof(a) == 10 && inet_lnaof(b) == 0x0304 && inet_netof(b) == 0xac10 && inet_lnaof(c) == 4 && inet_netof(c) == 0xc0a803);
  CHECK(inet_makeaddr(10, 0x020304).s == a.s && inet_makeaddr(0xac10, 0x0304).s == b.s && inet_makeaddr(0xc0a803, 4).s == c.s && inet_makeaddr(0x7f000000, 1).s == LOOPBACK);
  static const uint8_t kZeros[15];
  CHECK(!memcmp(in6addr_any, kZeros, 15) && !in6addr_any[15] && !memcmp(in6addr_loopback, kZeros, 15) && in6addr_loopback[15] == 1);
  errno = 0;
  CHECK(!if_nameindex() && errno == EACCES);
  if_freenameindex(NULL);
  return 0;
}
