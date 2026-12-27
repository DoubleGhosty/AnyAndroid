// The DNS resolver of libc (resolv.h, arpa/nameser.h, netdb.h's services): bionic's own code
// (runtime/third_party/bionic-dns), which reaches the application's sockets, streams and errno through the
// functions below (aa_dns_*, compat/aa_host.h). As on a phone, an application's own queries (res_query) know
// no name server: Android's names are resolved by netd, behind getaddrinfo and android_res_nquery.
#include <cstdarg>
#include <cstdint>
#include <cstdio>
#include <string>

#include "bionic/internal.h"
#include "third_party/bionic-dns/compat/exports.h"

namespace bionic = aa::bionic;

namespace {

// The shim `name`, called as the application calls it.
template <typename R, typename... A>
R shim(const char* name, A... args) {
  return reinterpret_cast<R(AA_SYSV*)(A...)>(bionic::lookup(name))(args...);
}

}  // namespace

extern "C" {

int* aa_dns_errno(void) { return &bionic::error_number(); }
int aa_dns_socket(int family, int type, int protocol) { return shim<int>("socket", family, type, protocol); }
int aa_dns_bind(int fd, const void* address, uint32_t length) { return shim<int>("bind", fd, address, length); }
int aa_dns_connect(int fd, const void* address, uint32_t length) { return shim<int>("connect", fd, address, length); }
int aa_dns_getpeername(int fd, void* address, uint32_t* length) { return shim<int>("getpeername", fd, address, length); }
int aa_dns_getsockopt(int fd, int level, int option, void* value, uint32_t* length) {
  return shim<int>("getsockopt", fd, level, option, value, length);
}
int aa_dns_setsockopt(int fd, int level, int option, const void* value, uint32_t length) {
  return shim<int>("setsockopt", fd, level, option, value, length);
}
int64_t aa_dns_send(int fd, const void* data, size_t length, int flags) { return shim<int64_t>("send", fd, data, length, flags); }
int64_t aa_dns_recvfrom(int fd, void* data, size_t length, int flags, void* from, uint32_t* from_length) {
  return shim<int64_t>("recvfrom", fd, data, length, flags, from, from_length);
}
int64_t aa_dns_read(int fd, void* data, size_t length) { return shim<int64_t>("read", fd, data, length); }
int64_t aa_dns_writev(int fd, const void* parts, int count) { return shim<int64_t>("writev", fd, parts, count); }
int aa_dns_poll(void* fds, uint64_t count, int64_t seconds, int64_t nanoseconds) {
  const int64_t timeout[2] = {seconds, nanoseconds};
  return shim<int>("ppoll", fds, count, &timeout[0], static_cast<const void*>(nullptr));
}
int aa_dns_fcntl(int fd, int command, int argument) { return shim<int>("fcntl", fd, command, argument); }
int aa_dns_close(int fd) { return shim<int>("close", fd); }
const char* aa_dns_inet_ntop(int family, const void* address, char* text, uint32_t size) {
  return shim<const char*>("inet_ntop", family, address, text, size);
}
int aa_dns_getaddrinfo(const char* node, const char* service, const void* hints, void** result) {
  return shim<int>("getaddrinfo", node, service, hints, result);
}
void aa_dns_freeaddrinfo(void* list) { shim<void>("freeaddrinfo", list); }
int aa_dns_getnameinfo(const void* address, uint32_t length, char* host, size_t host_length, char* service,
                       size_t service_length, int flags) {
  return shim<int>("getnameinfo", address, length, host, host_length, service, service_length, flags);
}
int aa_dns_gethostname(char* name, size_t size) { return shim<int>("gethostname", name, size); }
char* aa_dns_getenv(const char* name) { return shim<char*>("getenv", name); }
const char* aa_dns_strerror(int error) { return bionic::error_text(error); }
void aa_dns_random(void* data, size_t size) { shim<void>("arc4random_buf", data, size); }
int aa_dns_gettid(void) { return shim<int>("gettid"); }

// FILE is the application's.
void* aa_dns_stream(int fd) { return *static_cast<void**>(bionic::lookup(fd == 1 ? "stdout" : "stderr")); }
int aa_dns_fclose(void* file) { return shim<int>("fclose", file); }
int aa_dns_fprintf(void* file, const char* format, ...) {
  va_list ap, again;
  va_start(ap, format);
  va_copy(again, ap);
  const int length = std::vsnprintf(nullptr, 0, format, ap);
  va_end(ap);
  std::string text(size_t(length < 0 ? 0 : length), '\0');
  std::vsnprintf(text.data(), text.size() + 1, format, again);
  va_end(again);
  return shim<int>("fputs", text.c_str(), file) < 0 ? -1 : length;
}

}  // extern "C"

namespace aa::bionic {

void add_resolver(Table& t) {
  for (const aa_dns_export* e = aa_dns_exports; e->name; ++e) t[e->name] = e->address;
}

}  // namespace aa::bionic
