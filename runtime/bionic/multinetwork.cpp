// android/multinetwork.h of libandroid (android-17.0.0_r1): the network the process, its names and its sockets are
// bound to (libnetd_client over netd), the tags of its sockets, and DNS queries whose raw answer is read from a
// descriptor (DnsResolver's resnsend). There is one network here, the connectivity service's Ethernet, so a binding is
// checked and remembered, and changes no route. The Java side (NetworkUtils, TrafficStats) calls these functions, as
// its JNI does on a phone: both sides share one state.
// A query goes to Windows' name servers over UDP, then TCP, with res_nsend's order, retries and timeouts. Not done: the
// resolver's cache (every query is sent), private DNS, and Windows' own rules for names (NRPT, hosts), which only
// getaddrinfo follows.
#include <winsock2.h>
#include <ws2tcpip.h>
#include <iphlpapi.h>

#include <algorithm>
#include <atomic>
#include <chrono>
#include <cstdint>
#include <cstring>
#include <memory>
#include <optional>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

#include "bionic/internal.h"
#include "common/linux_net.h"
#include "vfs/vfs.h"

namespace aa::bionic {

namespace {

namespace lx = ::aa::linuxnet::lx;
using ::aa::linuxnet::linux_errno;

constexpr int kETIME = 62, kENONET = 64, kEREMOTEIO = 121;
constexpr int kEaiSystem = 11;

// The shim `name`, called as the application calls it.
template <typename R, typename... A>
R shim(const char* name, A... args) {
  return reinterpret_cast<R(AA_SYSV*)(A...)>(lookup(name))(args...);
}

// --- Networks (net.c, NetdClient.cpp, FwmarkServer.cpp) ----------------------------------------------------

constexpr uint32_t kHandleMagic = 0xcafed00d;
constexpr uint32_t kLocalNameServers = 0x80000000;  // NETID_USE_LOCAL_NAMESERVERS: past private DNS
constexpr uint32_t kTheNetwork = 100;               // NetIdManager.MIN_NET_ID: ConnectivityService's first network
constexpr uint32_t kLastNetwork = 65535 - 0x0400;   // MAX_NET_ID

std::atomic<uint32_t> g_process_network{0}, g_names_network{0};

bool network_id(uint64_t handle, uint32_t& id) {
  if (handle != 0 && uint32_t(handle) != kHandleMagic) return false;
  id = uint32_t(handle >> 32);
  return true;
}
uint64_t network_handle(uint32_t id) { return id ? uint64_t(id) << 32 | kHandleMagic : 0; }

// checkSocket: 0, or -errno for what is no internet socket.
int check_socket(int fd) {
  if (fd < 0) return -kEBADF;
  int32_t family = 0;
  uint32_t length = sizeof family;
  if (shim<int>("getsockopt", fd, int(lx::kSolSocket), int(lx::kSoDomain), &family, &length) != 0) return -error_number();
  return family == lx::kAfInet || family == lx::kAfInet6 ? 0 : -lx::kEAFNOSUPPORT;
}
// The device has one network at a time, with a new number each time it comes back. Which one it is, only the
// system's process knows: an application's takes any number ConnectivityService can have given (netd refuses
// those of networks that are gone).
int select_network(uint32_t id) { return id == 0 || (id >= kTheNetwork && id <= kLastNetwork) ? 0 : -kENONET; }

int set_network(uint64_t handle, std::atomic<uint32_t>& target) {
  uint32_t id = 0;
  if (!network_id(handle, id)) return fail(kEINVAL);
  if ((id & ~kLocalNameServers) == 0) {
    target = 0;
    return 0;
  }
  if (!process().internet) return fail(lx::kEPERM);  // the socket netd is asked to mark
  if (const int error = select_network(id & ~kLocalNameServers)) return fail(-error);
  target = id;
  return 0;
}
// getNetworkForResolv: the network a name is looked up on, 0 for the default one.
uint32_t names_network(uint32_t id) {
  if (id) return id;
  const uint32_t names = g_names_network;
  if (names & ~kLocalNameServers) return names;
  if (const uint32_t bound = g_process_network) return bound;
  return names;
}
// dns_open_proxy: 0, or the errno with which netd's resolver cannot be reached.
int resolver_error() {
  const char* mode = shim<const char*>("getenv", "ANDROID_DNS_MODE");
  if (mode && std::string_view(mode) == "local") return kENOSYS;
  return process().internet ? 0 : int(lx::kEPERM);
}

int AA_SYSV bi_android_setprocnetwork(uint64_t network) { return set_network(network, g_process_network); }
int AA_SYSV bi_android_setprocdns(uint64_t network) { return set_network(network, g_names_network); }
int AA_SYSV bi_android_getprocnetwork(uint64_t* network) {
  if (!network) return fail(kEINVAL);
  *network = network_handle(g_process_network);
  return 0;
}
int AA_SYSV bi_android_getprocdns(uint64_t* network) {
  if (!network) return fail(kEINVAL);
  if (const int error = resolver_error()) return fail(error);
  const uint32_t id = names_network(0);
  *network = network_handle((id & ~kLocalNameServers) ? id : kTheNetwork | (id & kLocalNameServers));
  return 0;
}
int AA_SYSV bi_android_setsocknetwork(uint64_t network, int fd) {
  uint32_t id = 0;
  if (!network_id(network, id)) return fail(kEINVAL);
  if (const int error = check_socket(fd)) return fail(-error);
  if (const int error = select_network(id)) return fail(-error);
  return 0;
}
// netd looks a name up on the default network when it does not know the one asked for (getNetworkForDnsLocked).
int AA_SYSV bi_android_getaddrinfofornetwork(uint64_t network, const char* node, const char* service, const void* hints,
                                             void** result) {
  uint32_t id = 0;
  if (!network_id(network, id)) {
    set_errno(kEINVAL);
    return kEaiSystem;
  }
  return shim<int>("android_getaddrinfofornet", node, service, hints, unsigned(id), 0u, result);
}

// --- Tags (NetdClient.cpp, BpfHandler.cpp): these return -errno, without setting errno ------------------------

// The kernel's cookie of a socket, by which netd's map knows it: the open file itself.
std::shared_ptr<vfs::OpenFile> socket_file(int fd, int& error) {
  auto file = fd < 0 ? nullptr : on_vfs<std::shared_ptr<vfs::OpenFile>>(nullptr, [&](vfs::Vfs& v) { return v.open_file(fd); });
  error = !file ? int(kEBADF) : !file->socket_kind() ? int(lx::kENOTSOCK) : 0;
  return error ? nullptr : file;
}

int AA_SYSV bi_android_tag_socket_with_uid(int fd, uint32_t /*tag*/, uint32_t uid) {
  if (const int error = check_socket(fd)) return error;
  if (uid != ~0u && uid != uint32_t(process().uid)) return -lx::kEPERM;  // UPDATE_DEVICE_STATS is the system's
  int error = 0;
  const auto file = socket_file(fd, error);
  if (!file) return -error;
  file->tagged = true;
  return 0;
}
int AA_SYSV bi_android_tag_socket(int fd, uint32_t tag) { return bi_android_tag_socket_with_uid(fd, tag, ~0u); }
int AA_SYSV bi_android_untag_socket(int fd) {
  int error = 0;
  const auto file = socket_file(fd, error);
  if (!file) return -error;
  return file->tagged.exchange(false) ? 0 : -kENOENT;
}
// ANDROID_NETWORK_BLOCKED_REASON_NONE: no packet is dropped by a rule of Android's (local network protection).
int32_t AA_SYSV bi_android_getnetworkblockedreason(int fd) {
  int error = 0;
  return socket_file(fd, error) ? 0 : -error;
}

// --- DNS queries: the resolver's side (DnsProxyListener.cpp, res_send.cpp) ------------------------------------

constexpr uint32_t kNoRetry = 1;  // ANDROID_RESOLV_NO_RETRY; the other flags are the cache's
constexpr size_t kHeaderSize = 12, kMaxUdpQuery = 512, kMaxPacket = 8 * 1024, kMaxServers = 4;
constexpr int kBaseTimeout = 5000, kAttempts = 2;  // RES_TIMEOUT (ms), RES_DFLRETRY
constexpr int kMaxQueries = 256;                   // MAX_QUERIES_PER_UID

using Bytes = std::vector<uint8_t>;
using Clock = std::chrono::steady_clock;

struct Closer {
  SOCKET s = INVALID_SOCKET;
  explicit Closer(SOCKET socket = INVALID_SOCKET) : s(socket) {}
  Closer(Closer&& other) noexcept : s(std::exchange(other.s, INVALID_SOCKET)) {}
  Closer(const Closer&) = delete;
  Closer& operator=(const Closer&) = delete;
  ~Closer() { close(); }
  void close() {
    if (s != INVALID_SOCKET) closesocket(s);
    s = INVALID_SOCKET;
  }
};

struct Server {
  sockaddr_storage address{};
  int length = 0;
  Closer udp;  // kept from one attempt to the next: a late answer still counts
};

// The name servers of Windows' interfaces, the preferred interface's first.
std::vector<Server> windows_name_servers() {
  std::vector<Server> servers;
  std::vector<uint64_t> buffer(4096);
  const ULONG flags = GAA_FLAG_SKIP_UNICAST | GAA_FLAG_SKIP_ANYCAST | GAA_FLAG_SKIP_MULTICAST | GAA_FLAG_SKIP_FRIENDLY_NAME;
  for (int turn = 0; turn < 4; ++turn) {
    ULONG size = ULONG(buffer.size() * sizeof(uint64_t));
    auto* first = reinterpret_cast<IP_ADAPTER_ADDRESSES*>(buffer.data());
    const ULONG result = GetAdaptersAddresses(AF_UNSPEC, flags, nullptr, first, &size);
    if (result == ERROR_BUFFER_OVERFLOW) {
      buffer.resize(size / sizeof(uint64_t) + 64);
      continue;
    }
    if (result != NO_ERROR) return servers;
    std::vector<std::pair<ULONG, const SOCKET_ADDRESS*>> found;
    for (const auto* a = first; a; a = a->Next) {
      if (a->OperStatus != IfOperStatusUp || a->IfType == IF_TYPE_SOFTWARE_LOOPBACK) continue;
      for (const auto* d = a->FirstDnsServerAddress; d; d = d->Next) {
        const bool v6 = d->Address.lpSockaddr->sa_family == AF_INET6;
        // fec0:0:0:ffff::1 to 3: what Windows lists for an interface without an IPv6 server.
        if (v6 && IN6_IS_ADDR_SITELOCAL(&reinterpret_cast<const sockaddr_in6*>(d->Address.lpSockaddr)->sin6_addr)) continue;
        found.emplace_back(v6 ? a->Ipv6Metric : a->Ipv4Metric, &d->Address);
      }
    }
    std::stable_sort(found.begin(), found.end(), [](const auto& a, const auto& b) { return a.first < b.first; });
    for (const auto& [metric, address] : found) {
      Server s;
      s.length = std::min<int>(address->iSockaddrLength, int(sizeof s.address));
      std::memcpy(&s.address, address->lpSockaddr, size_t(s.length));
      if (s.address.ss_family == AF_INET6) reinterpret_cast<sockaddr_in6&>(s.address).sin6_port = htons(53);
      else reinterpret_cast<sockaddr_in&>(s.address).sin_port = htons(53);
      const bool known = std::any_of(servers.begin(), servers.end(), [&](const Server& other) {
        return other.length == s.length && std::memcmp(&other.address, &s.address, size_t(s.length)) == 0;
      });
      if (!known && servers.size() < kMaxServers) servers.push_back(std::move(s));
    }
    return servers;
  }
  return servers;
}
std::vector<Server> name_servers() {
  if (!process().name_servers) return windows_name_servers();
  std::vector<Server> servers;
  for (const Bytes& bytes : process().name_servers()) {
    Server s;
    s.length = int(std::min(bytes.size(), sizeof s.address));
    if (s.length < 2) continue;
    std::memcpy(&s.address, bytes.data(), size_t(s.length));
    s.address.ss_family = ADDRESS_FAMILY(::aa::linuxnet::win_family(s.address.ss_family));
    servers.push_back(std::move(s));
  }
  return servers;
}

// Whether `s` is ready for `events` before `deadline`.
bool wait_for(SOCKET s, int16_t events, Clock::time_point deadline) {
  const auto left = std::chrono::duration_cast<std::chrono::milliseconds>(deadline - Clock::now()).count();
  WSAPOLLFD p{s, events, 0};
  return WSAPoll(&p, 1, int(std::max<int64_t>(left, 0))) > 0;
}
bool same_id(const Bytes& a, const Bytes& b) { return a[0] == b[0] && a[1] == b[1]; }
int code_of(const Bytes& answer) { return answer[3] & 15; }

enum class Outcome { kAnswer, kNextServer, kTruncated };

// send_dg: `heard` once the server answered anything, or let the time pass.
Outcome ask_udp(Server& server, const Bytes& query, int timeout, Bytes& answer, bool& heard) {
  if (server.udp.s == INVALID_SOCKET) {
    server.udp.s = ::socket(server.address.ss_family, SOCK_DGRAM, 0);
    if (server.udp.s == INVALID_SOCKET) return Outcome::kNextServer;
    if (::connect(server.udp.s, reinterpret_cast<const sockaddr*>(&server.address), server.length) != 0) {
      server.udp.close();
      return Outcome::kNextServer;
    }
  }
  if (::send(server.udp.s, reinterpret_cast<const char*>(query.data()), int(query.size()), 0) != int(query.size())) {
    server.udp.close();
    return Outcome::kNextServer;
  }
  const auto deadline = Clock::now() + std::chrono::milliseconds(timeout);
  for (;;) {
    if (!wait_for(server.udp.s, POLLRDNORM, deadline)) {
      heard = true;
      return Outcome::kNextServer;
    }
    answer.assign(kMaxPacket, 0);
    const int n = ::recv(server.udp.s, reinterpret_cast<char*>(answer.data()), int(answer.size()), 0);
    if (n <= 0) return Outcome::kNextServer;  // nobody listens there
    heard = true;
    if (size_t(n) < kHeaderSize) return Outcome::kNextServer;
    answer.resize(size_t(n));
    const bool ours = same_id(query, answer) &&
                      shim<int>("__res_queriesmatch", static_cast<const uint8_t*>(query.data()),
                                static_cast<const uint8_t*>(query.data() + query.size()),
                                static_cast<const uint8_t*>(answer.data()),
                                static_cast<const uint8_t*>(answer.data() + answer.size())) != 0;
    if (!ours) continue;  // of an earlier query
    const int code = code_of(answer);
    if (code == 2 || code == 4 || code == 5) return Outcome::kNextServer;  // SERVFAIL, NOTIMP, REFUSED
    if (answer[2] & 2) return Outcome::kTruncated;
    return Outcome::kAnswer;
  }
}

int connect_before(SOCKET s, const Server& server, Clock::time_point deadline) {
  u_long on = 1, off = 0;
  ioctlsocket(s, FIONBIO, &on);
  if (::connect(s, reinterpret_cast<const sockaddr*>(&server.address), server.length) != 0) {
    if (const int e = WSAGetLastError(); e != WSAEWOULDBLOCK) return linux_errno(e);
    if (!wait_for(s, POLLWRNORM, deadline)) return lx::kETIMEDOUT;
    int e = 0, length = sizeof e;
    getsockopt(s, SOL_SOCKET, SO_ERROR, reinterpret_cast<char*>(&e), &length);
    if (e) return linux_errno(e);
  }
  ioctlsocket(s, FIONBIO, &off);
  return 0;
}
// 0 once `size` bytes were read, else an errno.
int read_all(SOCKET s, uint8_t* out, size_t size) {
  while (size) {
    const int n = ::recv(s, reinterpret_cast<char*>(out), int(size), 0);
    if (n == 0) return lx::kECONNRESET;
    if (n < 0) return linux_errno(WSAGetLastError());
    out += n;
    size -= size_t(n);
  }
  return 0;
}
bool write_all(SOCKET s, const Bytes& data) {
  for (size_t at = 0; at < data.size();) {
    const int n = ::send(s, reinterpret_cast<const char*>(data.data() + at), int(data.size() - at), 0);
    if (n <= 0) return false;
    at += size_t(n);
  }
  return true;
}
// send_vc: 0 with the answer, else an errno. An answer that takes longer than `timeout` to come is given up, where
// res_send would wait for ever.
int ask_tcp(const Server& server, const Bytes& query, int timeout, Bytes& answer) {
  Closer s{::socket(server.address.ss_family, SOCK_STREAM, 0)};
  if (s.s == INVALID_SOCKET) return linux_errno(WSAGetLastError());
  const DWORD limit = DWORD(timeout);
  setsockopt(s.s, SOL_SOCKET, SO_RCVTIMEO, reinterpret_cast<const char*>(&limit), sizeof limit);
  if (const int error = connect_before(s.s, server, Clock::now() + std::chrono::milliseconds(timeout))) return error;
  Bytes sent = {uint8_t(query.size() >> 8), uint8_t(query.size())};
  sent.insert(sent.end(), query.begin(), query.end());
  if (!write_all(s.s, sent)) return linux_errno(WSAGetLastError(), true);
  for (;;) {
    uint8_t size[2];
    if (const int error = read_all(s.s, size, 2)) return error;
    answer.assign(size_t(size[0]) << 8 | size[1], 0);
    if (answer.size() < kHeaderSize) return lx::kEMSGSIZE;
    if (const int error = read_all(s.s, answer.data(), answer.size())) return error;
    if (!same_id(query, answer)) continue;
    if (answer.size() > kMaxPacket) {
      answer.resize(kMaxPacket);
      answer[2] |= 2;  // truncated
    }
    return 0;
  }
}

// The application closed its descriptor: nobody waits for the answer.
bool abandoned(SOCKET client) {
  char c;
  return wait_for(client, POLLRDNORM, Clock::now()) && ::recv(client, &c, 1, MSG_PEEK) <= 0;
}

// res_nsend: 0 with the answer, else an errno.
int resolve(std::vector<Server> servers, const Bytes& query, uint32_t flags, SOCKET client, Bytes& answer) {
  if (servers.empty()) return kESRCH;
  std::optional<size_t> only;  // without a retry, one server, which the random id chooses
  if ((flags & kNoRetry) && servers.size() > 1) only = (size_t(query[0]) | size_t(query[1]) << 8) % servers.size();
  const int attempts = (flags & kNoRetry) ? 1 : kAttempts;
  bool tcp = query.size() > kMaxUdpQuery, heard = false;
  int error = kETIME;
  for (int attempt = 0; attempt < attempts; ++attempt) {
    if (attempt > 0 && abandoned(client)) break;
    for (size_t i = 0; i < servers.size(); ++i) {
      if (only && i != *only) continue;
      int timeout = kBaseTimeout << i;
      if (i > 0) timeout /= int(servers.size());
      timeout = std::max(timeout, 1000);
      if (!tcp) {
        const Outcome outcome = ask_udp(servers[i], query, timeout, answer, heard);
        if (outcome == Outcome::kAnswer) return 0;
        if (outcome == Outcome::kNextServer) continue;
        tcp = true;
      }
      attempt = attempts;  // each server once
      error = ask_tcp(servers[i], query, timeout, answer);
      if (error == 0) return 0;
    }
  }
  return tcp ? error : heard ? int(lx::kETIMEDOUT) : int(lx::kECONNREFUSED);
}

// parseQuery: a message with a first question.
bool is_query(const Bytes& message) {
  alignas(16) uint8_t parsed[256], record[2048];  // ns_msg (80 bytes), ns_rr (1056)
  return shim<int>("ns_initparse", message.data(), int(message.size()), &parsed[0]) >= 0 &&
         shim<int>("ns_parserr", &parsed[0], 0, 0, &record[0]) >= 0;
}

void put32(Bytes& out, int32_t v) {
  for (int shift = 24; shift >= 0; shift -= 8) out.push_back(uint8_t(uint32_t(v) >> shift));
}

std::atomic<int> g_queries{0};

// ResNSendHandler::run: what the application reads, the answer's code (or -errno), its length, then its bytes.
Bytes reply_to(Bytes query, uint32_t flags, std::vector<Server> servers, SOCKET client) {
  Bytes reply, answer;
  if (!is_query(query)) {
    put32(reply, -kEINVAL);
    return reply;
  }
  const uint8_t id[2] = {query[0], query[1]};
  const uint32_t random = shim<uint32_t>("arc4random");
  query[0] = uint8_t(random);
  query[1] = uint8_t(random >> 8);
  int error = kEBUSY;
  if (g_queries.fetch_add(1) < kMaxQueries) error = resolve(std::move(servers), query, flags, client, answer);
  g_queries.fetch_sub(1);
  if (error) {
    put32(reply, -error);
    return reply;
  }
  answer[0] = id[0];
  answer[1] = id[1];
  put32(reply, code_of(answer));
  put32(reply, int32_t(answer.size()));
  reply.insert(reply.end(), answer.begin(), answer.end());
  return reply;
}

// --- DNS queries: the application's side (NetdClient.cpp) -------------------------------------------------------

constexpr size_t kMaxCommand = 4096;  // CMD_BUF_SIZE of FrameworkListener: the command as text, the message in base 64

int send_query(uint32_t network, const uint8_t* message, size_t size, uint32_t flags) {
  if (size > kMaxCommand) return -lx::kEMSGSIZE;
  const size_t command = std::string_view("resnsend ").size() + std::to_string(names_network(network)).size() + 1 +
                         std::to_string(flags).size() + 1 + (size + 2) / 3 * 4 + 1;
  if (command > kMaxCommand) return -lx::kEMSGSIZE;
  if (const int error = resolver_error()) return -error;
  uintptr_t client = 0;
  const int fd = loopback_descriptor(client);
  if (fd < 0) return -error_number();
  ::aa::linuxnet::ensure_winsock();
  quiet_thread([client, flags, query = Bytes(message, message + size), servers = name_servers()]() mutable {
    Closer s{SOCKET(client)};
    write_all(s.s, reply_to(std::move(query), flags, std::move(servers), s.s));
  }).detach();
  return fd;
}

int AA_SYSV bi_android_res_nsend(uint64_t network, const uint8_t* message, size_t size, uint32_t flags) {
  uint32_t id = 0;
  if (!network_id(network, id)) return -kENONET;
  return send_query(id, message, size, flags);
}
int AA_SYSV bi_android_res_nquery(uint64_t network, const char* name, int ns_class, int type, uint32_t flags) {
  uint32_t id = 0;
  if (!network_id(network, id)) return -kENONET;
  uint8_t message[kMaxCommand] = {};
  const int size = shim<int>("res_mkquery", 0, name, ns_class, type, static_cast<const uint8_t*>(nullptr), 0,
                             static_cast<const uint8_t*>(nullptr), &message[0], int(sizeof message));
  if (size < 0) return -lx::kEMSGSIZE;  // a label or a name too long
  return send_query(id, message, size_t(size), flags);
}

// readBE32: a short read leaves errno as it was, which resNetworkResult returns.
bool read32(int fd, int32_t& value) {
  uint8_t b[4];
  if (shim<int64_t>("read", fd, static_cast<void*>(b), sizeof b) < int64_t(sizeof b)) return false;
  value = int32_t(uint32_t(b[0]) << 24 | uint32_t(b[1]) << 16 | uint32_t(b[2]) << 8 | b[3]);
  return true;
}
int read_answer(int fd, int* code, uint8_t* answer, size_t size) {
  int32_t value = 0;
  if (!read32(fd, value)) return -error_number();
  if (value < 0) return value;
  *code = value;
  if (!read32(fd, value)) return -kEREMOTEIO;
  if (size < size_t(value)) return -lx::kEMSGSIZE;
  for (int32_t at = 0; at < value;) {
    const int64_t n = shim<int64_t>("read", fd, static_cast<void*>(answer + at), size_t(value - at));
    if (n < 0) return -error_number();
    if (n == 0) return -kEIO;
    at += int32_t(n);
  }
  return value;
}
int AA_SYSV bi_android_res_nresult(int fd, int* code, uint8_t* answer, size_t size) {
  const int result = read_answer(fd, code, answer, size);
  shim<int>("close", fd);
  return result;
}
void AA_SYSV bi_android_res_cancel(int fd) { shim<int>("close", fd); }

}  // namespace

void add_multinetwork(Table& t) {
#define AA_SHIM(name) t[#name] = addr(&bi_##name)
  AA_SHIM(android_setprocnetwork);
  AA_SHIM(android_getprocnetwork);
  AA_SHIM(android_setprocdns);
  AA_SHIM(android_getprocdns);
  AA_SHIM(android_setsocknetwork);
  AA_SHIM(android_getaddrinfofornetwork);
  AA_SHIM(android_tag_socket);
  AA_SHIM(android_tag_socket_with_uid);
  AA_SHIM(android_untag_socket);
  AA_SHIM(android_getnetworkblockedreason);
  AA_SHIM(android_res_nquery);
  AA_SHIM(android_res_nsend);
  AA_SHIM(android_res_nresult);
  AA_SHIM(android_res_cancel);
#undef AA_SHIM
}

}  // namespace aa::bionic
