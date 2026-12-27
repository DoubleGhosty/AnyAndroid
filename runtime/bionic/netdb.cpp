// The host lookups of netdb.h (gethnamaddr.c, sethostent.c and nsdispatch.c at android-17.0.0_r1) and the small
// functions of the network headers: netinet/ether.h, net/if.h's list, arpa/inet.h's classes of addresses.
// gethostbyname and its kin ask the system, as an application's do through netd: the names come from getaddrinfo
// and getnameinfo (net.cpp), written in the caller's buffer as android_read_hostent does; netd's failures all
// become HOST_NOT_FOUND. Networks and protocols have no file on Android: nothing is found.
#include <winsock2.h>
#include <ws2tcpip.h>

#include <algorithm>
#include <atomic>
#include <cctype>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <string>
#include <vector>

#include "bionic/internal.h"
#include "common/linux_net.h"

namespace aa::bionic {

namespace {

namespace lx = ::aa::linuxnet::lx;

constexpr int kHostNotFound = 1, kNetdbInternal = -1;

template <typename R, typename... A>
R shim(const char* name, A... args) {
  return reinterpret_cast<R(AA_SYSV*)(A...)>(lookup(name))(args...);
}
int& host_error() { return *shim<int*>("__get_h_errno"); }

// --- Hosts ------------------------------------------------------------------------------------------------

struct Hostent {
  char* name;
  char** aliases;
  int family, length;
  char** addresses;
};
static_assert(sizeof(Hostent) == 32);
struct Host {
  int family = 0;
  std::vector<std::string> names;      // the official one, then the aliases
  std::vector<std::string> addresses;  // their bytes
};
constexpr size_t kMost = 34;  // MAXALIASES and MAXADDRS, less the null

// What a function that uses the thread's own memory returns (res_static).
struct Results {
  Hostent host;
  char buffer[8 * 1024];
  size_t next = 0;  // gethostent's entry
};
Results& results() {
  thread_local Results r;
  return r;
}

// `h` in `buffer`: null with ENOSPC when it does not fit.
Hostent* write(const Host& h, Hostent* out, char* buffer, size_t size, int* error) {
  size_t used = 0;
  const auto place = [&](const void* bytes, size_t n, size_t alignment) -> char* {
    used += (0 - reinterpret_cast<uintptr_t>(buffer + used)) & (alignment - 1);
    if (used > size || size - used < n) return nullptr;
    char* const at = buffer + used;
    std::memcpy(at, bytes, n);
    used += n;
    return at;
  };
  std::vector<char*> names, addresses;
  bool fits = true;
  for (const std::string& name : h.names) {
    if (names.size() > kMost) break;
    names.push_back(place(name.c_str(), name.size() + 1, 1));
    fits = fits && names.back();
  }
  for (const std::string& address : h.addresses) {
    if (addresses.size() == kMost) break;
    addresses.push_back(place(address.data(), address.size(), 4));
    fits = fits && addresses.back();
  }
  names.push_back(nullptr);
  addresses.push_back(nullptr);
  char* const aliases = fits ? place(names.data() + 1, (names.size() - 1) * sizeof(char*), 8) : nullptr;
  char* const list = aliases ? place(addresses.data(), addresses.size() * sizeof(char*), 8) : nullptr;
  if (!list) {
    *error = kNetdbInternal;
    set_errno(kENOSPC);
    return nullptr;
  }
  *out = {names[0], reinterpret_cast<char**>(aliases), h.family, h.family == lx::kAfInet ? 4 : 16, reinterpret_cast<char**>(list)};
  *error = 0;
  return out;
}

bool same(const std::string& a, const char* b) { return !_stricmp(a.c_str(), b); }

// _hf_gethtbyname2: every line that has the name gives its address, the first one the names.
Host from_file(const char* name, int family) {
  Host h;
  for (const HostsEntry& e : hosts_entries()) {
    if (e.family != family || std::none_of(e.names.begin(), e.names.end(), [&](const std::string& n) { return same(n, name); })) continue;
    if (h.names.empty()) h.names = e.names;
    h.family = family;
    h.addresses.emplace_back(reinterpret_cast<const char*>(e.address), family == lx::kAfInet ? 4 : 16);
  }
  return h;
}

struct Addrinfo {
  int flags, family, socktype, protocol;
  uint32_t addrlen;
  char* canonname;
  uint8_t* addr;
  Addrinfo* next;
};

Host by_name(const char* name, int family) {
  Host h;
  const size_t length = name ? std::strlen(name) : 0;
  if (!length || (family != lx::kAfInet && family != lx::kAfInet6)) return h;
  // Only digits and dots, or an IPv6 address: not a name, unless a dot ends it.
  const auto only = [&](const char* others, int (*digit)(int)) {
    return name[length - 1] != '.' && std::all_of(name, name + length, [&](char c) { return digit(uint8_t(c)) || std::strchr(others, c); });
  };
  if ((std::isdigit(uint8_t(name[0])) && only(".", &std::isdigit)) ||
      ((std::isxdigit(uint8_t(name[0])) || name[0] == ':') && std::strchr(name, ':') && only(":.", &std::isxdigit))) {
    char address[16];
    if (::inet_pton(::aa::linuxnet::win_family(family), name, address) != 1) return h;
    h.family = family;
    h.names = {name};
    h.addresses = {std::string(address, family == lx::kAfInet ? 4 : 16)};
    return h;
  }
  h = from_file(name, family);
  if (h.family) return h;
  Addrinfo hints{};
  hints.flags = 2;  // AI_CANONNAME
  hints.family = family;
  hints.socktype = lx::kSockStream;
  Addrinfo* found = nullptr;
  if (shim<int>("getaddrinfo", name, static_cast<const char*>(nullptr), &hints, &found) || !found) return h;
  h.family = family;
  h.names = {found->canonname && *found->canonname ? found->canonname : name};
  if (!same(h.names[0], name)) h.names.push_back(name);
  for (const Addrinfo* a = found; a; a = a->next) {
    if (a->family != family) continue;
    h.addresses.emplace_back(reinterpret_cast<const char*>(a->addr) + (family == lx::kAfInet ? 4 : 8), family == lx::kAfInet ? 4 : 16);
  }
  shim<void>("freeaddrinfo", found);
  if (h.addresses.empty()) return Host();
  return h;
}

Host by_address(const void* address, uint32_t length, int family) {
  Host h;
  const auto* bytes = static_cast<const uint8_t*>(address);
  if (family == lx::kAfInet6 && length == 16) {
    if (bytes[0] == 0xfe && bytes[1] >= 0x80) return h;  // link-local, site-local
    static const uint8_t kZeros[10] = {};
    const bool mapped = bytes[10] == 0xff && bytes[11] == 0xff, compatible = !bytes[10] && !bytes[11] && (bytes[12] || bytes[13] || bytes[14]);
    if (!std::memcmp(bytes, kZeros, sizeof kZeros) && (mapped || compatible)) bytes += 12, length = 4, family = lx::kAfInet;
  }
  if (length != (family == lx::kAfInet ? 4u : 16u)) return h;
  uint8_t sa[28] = {};
  sa[0] = uint8_t(family);
  std::memcpy(sa + (family == lx::kAfInet ? 4 : 8), bytes, length);
  for (const HostsEntry& e : hosts_entries()) {
    if (e.family == family && !e.names.empty() && !std::memcmp(e.address, bytes, length)) {
      h.names = e.names;
      break;
    }
  }
  char name[1025];
  if (h.names.empty()) {
    constexpr int kNameRequired = 4;
    if (shim<int>("getnameinfo", static_cast<const void*>(sa), uint32_t(family == lx::kAfInet ? 16 : 28), &name[0], size_t(sizeof name),
                  static_cast<char*>(nullptr), size_t(0), kNameRequired)) {
      return h;
    }
    h.names = {name};
  }
  h.family = family;
  h.addresses = {std::string(reinterpret_cast<const char*>(bytes), length)};
  return h;
}

Hostent* answer(const Host& h, Hostent* out, char* buffer, size_t size, int* error) {
  if (h.family) return write(h, out, buffer, size, error);
  *error = kHostNotFound;
  return nullptr;
}
// h_errno_to_result: what the _r functions return.
int result_of(const int* error) {
  if (*error == kNetdbInternal && error_number() == kENOSPC) {
    set_errno(kERANGE);
    return kERANGE;
  }
  return *error == kHostNotFound ? 0 : *error;
}

int AA_SYSV bi_gethostbyname2_r(const char* name, int family, Hostent* out, char* buffer, size_t size, Hostent** result, int* error) {
  *result = answer(by_name(name, family), out, buffer, size, error);
  return result_of(error);
}
int AA_SYSV bi_gethostbyname_r(const char* name, Hostent* out, char* buffer, size_t size, Hostent** result, int* error) {
  return bi_gethostbyname2_r(name, lx::kAfInet, out, buffer, size, result, error);
}
int AA_SYSV bi_gethostbyaddr_r(const void* address, uint32_t length, int family, Hostent* out, char* buffer, size_t size,
                               Hostent** result, int* error) {
  *result = answer(by_address(address, length, family), out, buffer, size, error);
  return result_of(error);
}
Hostent* AA_SYSV bi_gethostbyname2(const char* name, int family) {
  Results& r = results();
  return answer(by_name(name, family), &r.host, r.buffer, sizeof r.buffer, &host_error());
}
Hostent* AA_SYSV bi_gethostbyname(const char* name) { return bi_gethostbyname2(name, lx::kAfInet); }
Hostent* AA_SYSV bi_gethostbyaddr(const void* address, uint32_t length, int family) {
  Results& r = results();
  return answer(by_address(address, length, family), &r.host, r.buffer, sizeof r.buffer, &host_error());
}
// The network they name is not distinguished: there is one.
int AA_SYSV bi_getaddrinfofornet(const char* node, const char* service, const void* hints, unsigned, unsigned, void** result) {
  return shim<int>("getaddrinfo", node, service, hints, result);
}
int AA_SYSV bi_getaddrinfofornetcontext(const char* node, const char* service, const void* hints, const void*, void** result) {
  return shim<int>("getaddrinfo", node, service, hints, result);
}

void AA_SYSV bi_rewind_hosts(int) { results().next = 0; }
void AA_SYSV bi_endhostent() { results().next = 0; }
Hostent* AA_SYSV bi_gethostent() {
  Results& r = results();
  const std::vector<HostsEntry> entries = hosts_entries();
  Host h;
  if (r.next < entries.size()) {
    const HostsEntry& e = entries[r.next++];
    h.family = e.family;
    h.names = e.names;
    h.addresses = {std::string(reinterpret_cast<const char*>(e.address), e.family == lx::kAfInet ? 4 : 16)};
  }
  return answer(h, &r.host, r.buffer, sizeof r.buffer, &host_error());
}

void* AA_SYSV bi_nothing() { return nullptr; }
void AA_SYSV bi_no_effect() {}

// nsdispatch: the callbacks of `table` for each source of `sources`, until one answers. The arguments past
// `sources` reach them as a va_list, in the caller's form (`arguments`, of `size` bytes).
struct Method {
  const char* source;
  int(AA_SYSV* callback)(void* result, void* data, void* arguments);
  void* data;
};
struct Source {
  const char* name;
  uint32_t flags;
};
int AA_SYSV dispatch(void* result, const Method* table, const Source* sources, const void* arguments, size_t size) {
  constexpr int kUnavailable = 2, kNotFound = 4, kForceAll = 0x100;
  int status = 0;
  for (const Source* s = sources; s->name; ++s) {
    status = 0;
    const Method* m = table;
    while (m && m->source && _stricmp(m->source, s->name)) ++m;
    if (!m || !m->source || !m->callback) continue;
    alignas(16) uint8_t copy[32];  // a va_list is used up by the one it is given to
    std::memcpy(copy, arguments, size);
    status = m->callback(result, m->data, copy);
    if (sources[0].flags & kForceAll) continue;
    if (uint32_t(status) & s->flags) break;
    if ((status & kUnavailable) && error_number() == kENOSPC) break;
  }
  status &= 0xff;
  return status ? status : kNotFound;
}
int AA_SYSV bi_nsdispatch(void* result, const Method* table, const char* database, const char* method, const Source* sources, ...) {
  if (!database || !method || !sources) return 2;
  AA_SYSV_VA_START(ap, sources);
  const int status = dispatch(result, table, sources, AA_SYSV_VA_PTR(ap), sizeof(SysvVaList));
  AA_SYSV_VA_END(ap);
  return status;
}

// --- Addresses ----------------------------------------------------------------------------------------------

struct EtherAddress {
  uint8_t octet[6];
};
EtherAddress* AA_SYSV bi_ether_aton_r(const char* text, EtherAddress* out) {
  unsigned bytes[6];
  int end = 0;
  if (std::sscanf(text, "%x:%x:%x:%x:%x:%x%n", &bytes[0], &bytes[1], &bytes[2], &bytes[3], &bytes[4], &bytes[5], &end) != 6 || text[end]) return nullptr;
  if (std::any_of(bytes, bytes + 6, [](unsigned b) { return b > 0xff; })) return nullptr;
  for (int i = 0; i < 6; ++i) out->octet[i] = uint8_t(bytes[i]);
  return out;
}
EtherAddress* AA_SYSV bi_ether_aton(const char* text) {
  static EtherAddress address;
  return bi_ether_aton_r(text, &address);
}
char* AA_SYSV bi_ether_ntoa_r(const EtherAddress* a, char* text) {
  std::snprintf(text, 18, "%02x:%02x:%02x:%02x:%02x:%02x", a->octet[0], a->octet[1], a->octet[2], a->octet[3], a->octet[4], a->octet[5]);
  return text;
}
char* AA_SYSV bi_ether_ntoa(const EtherAddress* a) {
  static char text[18];
  return bi_ether_ntoa_r(a, text);
}

uint32_t AA_SYSV bi_inet_network(const char* text) { return ntohl(shim<uint32_t>("inet_addr", text)); }
// The bits of the host in an address of class A, B or C.
int host_bits(uint32_t address) { return !(address >> 31) ? 24 : (address >> 30) == 2 ? 16 : 8; }
uint32_t AA_SYSV bi_inet_lnaof(uint32_t in) { return ntohl(in) & ((1u << host_bits(ntohl(in))) - 1); }
uint32_t AA_SYSV bi_inet_netof(uint32_t in) { return ntohl(in) >> host_bits(ntohl(in)); }
uint32_t AA_SYSV bi_inet_makeaddr(uint32_t net, uint32_t host) {
  if (net >= 1u << 24) return htonl(net | host);
  const int bits = net < 128 ? 24 : net < 65536 ? 16 : 8;
  return htonl(net << bits | (host & ((1u << bits) - 1)));
}
alignas(4) const uint8_t kAny[16] = {};
alignas(4) const uint8_t kLoopback[16] = {0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 1};

// if_nameindex asks the kernel for the links (RTM_GETLINK), which an application targeting Android 11 or later
// may not: getifaddrs and if_nametoindex are what it has (net.cpp).
void* AA_SYSV bi_if_nameindex() { return set_errno(kEACCES), nullptr; }
struct NamedIndex {
  unsigned index;
  char* name;
};
void AA_SYSV bi_if_freenameindex(NamedIndex* list) {
  for (NamedIndex* i = list; i && (i->index || i->name); ++i) std::free(i->name);
  std::free(list);
}

// bindresvport: `fd` bound to a port from 600 to 1023.
int AA_SYSV bi_bindresvport(int fd, sockaddr_in* address) {
  constexpr int kFirst = 600, kPorts = 1024 - kFirst;
  static std::atomic<unsigned> next{unsigned(GetCurrentProcessId())};
  sockaddr_in any{};
  if (!address) {
    address = &any;
    address->sin_family = AF_INET;
  }
  if (address->sin_family != AF_INET) return fail(96);  // EPFNOSUPPORT
  for (int tries = 0; tries < kPorts; ++tries) {
    address->sin_port = htons(uint16_t(kFirst + next++ % kPorts));
    const int r = shim<int>("bind", fd, static_cast<const void*>(address), uint32_t(sizeof *address));
    if (r >= 0) return r;
  }
  return -1;
}

}  // namespace

std::vector<HostsEntry> hosts_entries() {
  std::vector<HostsEntry> entries;
  if (!process().vfs) return entries;
  const int saved = error_number();
  const std::string text = on_vfs(std::string(), [](vfs::Vfs& v) {
    const std::vector<uint8_t> bytes = v.read_file("/system/etc/hosts", 1u << 20);
    return std::string(bytes.begin(), bytes.end());
  });
  set_errno(saved);
  // netbsd_gethostent_r: a line without its end is not read.
  for (size_t at = 0, end; (end = text.find('\n', at)) != text.npos; at = end + 1) {
    std::string line = text.substr(at, end - at);
    line.resize(std::min(line.find('#'), line.size()));
    std::vector<std::string> words;
    for (size_t from = 0; from < line.size();) {
      const size_t to = std::min(line.find_first_of(" \t", from), line.size());
      if (to > from) words.push_back(line.substr(from, to - from));
      from = to + 1;
    }
    if (words.size() < 2) continue;
    HostsEntry e{};
    if (::inet_pton(AF_INET6, words[0].c_str(), e.address) == 1) e.family = lx::kAfInet6;
    else if (::inet_pton(AF_INET, words[0].c_str(), e.address) == 1) e.family = lx::kAfInet;
    else continue;
    e.names.assign(words.begin() + 1, words.end());
    entries.push_back(std::move(e));
  }
  return entries;
}

void add_netdb(Table& t) {
  t["gethostbyname"] = addr(&bi_gethostbyname);
  t["gethostbyname2"] = addr(&bi_gethostbyname2);
  t["gethostbyname_r"] = addr(&bi_gethostbyname_r);
  t["gethostbyname2_r"] = addr(&bi_gethostbyname2_r);
  t["gethostbyaddr"] = addr(&bi_gethostbyaddr);
  t["gethostbyaddr_r"] = addr(&bi_gethostbyaddr_r);
  t["gethostent"] = addr(&bi_gethostent);
  t["sethostent"] = addr(&bi_rewind_hosts);
  t["endhostent"] = addr(&bi_endhostent);
  t["android_getaddrinfofornet"] = addr(&bi_getaddrinfofornet);
  t["android_getaddrinfofornetcontext"] = addr(&bi_getaddrinfofornetcontext);
  t["android_gethostbynamefornet"] = t["android_gethostbynamefornetcontext"] = addr(&bi_gethostbyname2);
  t["android_gethostbyaddrfornet"] = t["android_gethostbyaddrfornetcontext"] = addr(&bi_gethostbyaddr);
  for (const char* name : {"getnetbyaddr", "getnetbyname", "getnetent", "getprotobyname", "getprotobynumber", "getprotoent"}) {
    t[name] = addr(&bi_nothing);
  }
  for (const char* name : {"setnetent", "endnetent", "setprotoent", "endprotoent"}) t[name] = addr(&bi_no_effect);
  t["nsdispatch"] = addr(&bi_nsdispatch);
  t["nsdispatch$va"] = addr(&dispatch);  // guest_abi.cpp
  t["ether_aton"] = addr(&bi_ether_aton);
  t["ether_aton_r"] = addr(&bi_ether_aton_r);
  t["ether_ntoa"] = addr(&bi_ether_ntoa);
  t["ether_ntoa_r"] = addr(&bi_ether_ntoa_r);
  t["inet_network"] = addr(&bi_inet_network);
  t["inet_lnaof"] = addr(&bi_inet_lnaof);
  t["inet_netof"] = addr(&bi_inet_netof);
  t["inet_makeaddr"] = addr(&bi_inet_makeaddr);
  t["in6addr_any"] = const_cast<uint8_t*>(kAny);
  t["in6addr_loopback"] = const_cast<uint8_t*>(kLoopback);
  t["if_nameindex"] = addr(&bi_if_nameindex);
  t["if_freenameindex"] = addr(&bi_if_freenameindex);
  t["bindresvport"] = addr(&bi_bindresvport);
}

}  // namespace aa::bionic
