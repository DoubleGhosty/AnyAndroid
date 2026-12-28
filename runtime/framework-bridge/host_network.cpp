// The PC's network, for aa.host.services.ConnectivityService: what Windows says of the interface
// its default route goes through, and a thread's wait for the next change.
//
// - nativeState: null without a default route, else one line per fact:
//     interface <name> <mtu> <Windows' index>   the name NetworkInterface gives it (eth0, wlan0)
//     hint <level> <cost> <roaming>             NL_NETWORK_CONNECTIVITY_LEVEL_HINT and _COST_HINT
//     address <address>/<prefix length>
//     gateway4 <address>, gateway6 <address>    the default routes; "-" for a link without gateway
//     dns <address>
//     domains <suffix>
// - nativeAwaitChange: returns once Windows announced a change of its interfaces, addresses, routes
//   or connectivity since the number given, and none for a moment (a cable gives a burst of them), or
//   after the time given.
// - nativeSimulate: a state of the caller's instead of Windows' (null: Windows' again), for the
//   tests, which cannot unplug the PC. The environment's AA_HOST_NETWORK is such a state from the
//   start, its lines separated by "|" ("off": no network).
#include <winsock2.h>
#include <ws2tcpip.h>
#include <ws2ipdef.h>
#include <iphlpapi.h>
#include <netioapi.h>

#include <atomic>
#include <chrono>
#include <cstdint>
#include <cstdlib>
#include <cstring>
#include <limits>
#include <mutex>
#include <optional>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

#include "common/log.h"
#include "framework-bridge/internal.h"

namespace aa::bridge {

namespace {

using rt::Handle;
using rt::kNull;
using rt::NativeArgs;
using rt::Runtime;

using Lines = std::vector<std::string>;

// nldef.h of Windows 10 2004, which MinGW does not have: NL_NETWORK_CONNECTIVITY_HINT.
struct ConnectivityHint {
  int32_t level = 0;  // 0 unknown, 1 none, 2 local access, 3 Internet, 4 constrained (a sign-in page), 5 hidden
  int32_t cost = 0;   // 0 unknown, 1 unrestricted, 2 fixed, 3 variable
  BOOLEAN approaching_limit = 0, over_limit = 0, roaming = 0;
};
static_assert(sizeof(ConnectivityHint) == 12);

template <typename F>
F iphlpapi(const char* name) {
  static const HMODULE dll = GetModuleHandleW(L"iphlpapi.dll");
  return dll ? reinterpret_cast<F>(reinterpret_cast<void*>(GetProcAddress(dll, name))) : nullptr;
}

ConnectivityHint hint_of(NET_IFINDEX index) {
  using Get = DWORD(WINAPI*)(NET_IFINDEX, ConnectivityHint*);
  static const Get get = iphlpapi<Get>("GetNetworkConnectivityHintForInterface");
  ConnectivityHint hint;
  if (!get || get(index, &hint) != NO_ERROR) hint = {};
  return hint;
}

std::string text_of(const sockaddr* address) {
  char text[INET6_ADDRSTRLEN] = {};
  const void* bytes = address->sa_family == AF_INET6 ? static_cast<const void*>(&reinterpret_cast<const sockaddr_in6*>(address)->sin6_addr)
                                                     : &reinterpret_cast<const sockaddr_in*>(address)->sin_addr;
  return inet_ntop(address->sa_family, bytes, text, sizeof text) ? text : "";
}

struct DefaultRoute {
  NET_IFINDEX index = 0;
  std::string gateway;
  uint64_t metric = std::numeric_limits<uint64_t>::max();
};

// The default route Windows prefers for a family: the lowest sum of the route's and the interface's metrics.
DefaultRoute default_route(ADDRESS_FAMILY family, NET_IFINDEX only = 0) {
  DefaultRoute best;
  MIB_IPFORWARD_TABLE2* table = nullptr;
  if (GetIpForwardTable2(family, &table) != NO_ERROR) return best;
  for (ULONG i = 0; i < table->NumEntries; ++i) {
    const MIB_IPFORWARD_ROW2& row = table->Table[i];
    if (row.DestinationPrefix.PrefixLength != 0 || row.Loopback || (only && row.InterfaceIndex != only)) continue;
    MIB_IPINTERFACE_ROW itf;
    InitializeIpInterfaceEntry(&itf);
    itf.Family = family;
    itf.InterfaceIndex = row.InterfaceIndex;
    if (GetIpInterfaceEntry(&itf) != NO_ERROR || !itf.Connected) continue;
    const uint64_t metric = uint64_t(row.Metric) + itf.Metric;
    if (metric >= best.metric) continue;
    const auto* hop = reinterpret_cast<const sockaddr*>(&row.NextHop);
    const bool on_link = family == AF_INET ? row.NextHop.Ipv4.sin_addr.s_addr == 0 : bool(IN6_IS_ADDR_UNSPECIFIED(&row.NextHop.Ipv6.sin6_addr));
    best = {row.InterfaceIndex, on_link ? "-" : text_of(hop), metric};
  }
  FreeMibTable(table);
  return best;
}

// The adapters, as GetAdaptersAddresses lists them.
std::vector<uint64_t> adapters() {
  std::vector<uint64_t> buffer(4096);
  for (int turn = 0; turn < 4; ++turn) {
    ULONG size = ULONG(buffer.size() * sizeof(uint64_t));
    const ULONG result = GetAdaptersAddresses(AF_UNSPEC, GAA_FLAG_SKIP_ANYCAST | GAA_FLAG_SKIP_MULTICAST | GAA_FLAG_SKIP_FRIENDLY_NAME,
                                              nullptr, reinterpret_cast<IP_ADAPTER_ADDRESSES*>(buffer.data()), &size);
    if (result == NO_ERROR) return buffer;
    if (result != ERROR_BUFFER_OVERFLOW) break;
    buffer.resize(size / sizeof(uint64_t) + 64);
  }
  return {};
}

std::optional<Lines> windows_state() {
  DefaultRoute v4 = default_route(AF_INET), v6 = default_route(AF_INET6);
  const NET_IFINDEX index = v4.index ? v4.index : v6.index;
  if (!index) return std::nullopt;
  if (v6.index != index) v6 = default_route(AF_INET6, index);
  const std::vector<uint64_t> buffer = adapters();
  const IP_ADAPTER_ADDRESSES* adapter = buffer.empty() ? nullptr : reinterpret_cast<const IP_ADAPTER_ADDRESSES*>(buffer.data());
  while (adapter && adapter->IfIndex != index && adapter->Ipv6IfIndex != index) adapter = adapter->Next;
  if (!adapter || adapter->OperStatus != IfOperStatusUp) return std::nullopt;

  Lines lines;
  // A tunnel (a VPN) is no interface of NetworkInterface's: it goes by the first wired one's name.
  std::string name = native_interface_name(index);
  if (name.empty()) name = "eth0";
  lines.push_back("interface " + name + " " + std::to_string(adapter->Mtu) + " " + std::to_string(index));
  const ConnectivityHint hint = hint_of(index);
  lines.push_back("hint " + std::to_string(hint.level) + " " + std::to_string(hint.cost) + " " + std::to_string(hint.roaming ? 1 : 0));
  const auto family_known = [](const sockaddr* a) { return a && (a->sa_family == AF_INET || a->sa_family == AF_INET6); };
  bool address = false;
  for (const auto* u = adapter->FirstUnicastAddress; u; u = u->Next) {
    if (!family_known(u->Address.lpSockaddr) || (u->DadState != IpDadStatePreferred && u->DadState != IpDadStateDeprecated)) continue;
    lines.push_back("address " + text_of(u->Address.lpSockaddr) + "/" + std::to_string(u->OnLinkPrefixLength));
    address = true;
  }
  if (!address) return std::nullopt;  // the route is there before the address is
  if (v4.index == index) lines.push_back("gateway4 " + v4.gateway);
  if (v6.index == index) lines.push_back("gateway6 " + v6.gateway);
  for (const auto* d = adapter->FirstDnsServerAddress; d; d = d->Next) {
    const sockaddr* a = d->Address.lpSockaddr;
    // fec0:0:0:ffff::1 to 3: what Windows lists for an interface without an IPv6 server.
    if (!family_known(a) || (a->sa_family == AF_INET6 && IN6_IS_ADDR_SITELOCAL(&reinterpret_cast<const sockaddr_in6*>(a)->sin6_addr))) continue;
    lines.push_back("dns " + text_of(a));
  }
  std::string suffix;
  for (const wchar_t* c = adapter->DnsSuffix; c && *c; ++c) {
    if (*c <= L' ' || *c > L'~') {
      suffix.clear();
      break;
    }
    suffix += char(*c);
  }
  if (!suffix.empty()) lines.push_back("domains " + suffix);
  return lines;
}

std::atomic<int64_t> g_changes{0};  // counted by Windows' threads, which do nothing else here

struct Simulation {
  std::mutex lock;
  bool on = false;
  std::optional<Lines> state;
};
Simulation& simulation() {
  static auto* s = [] {  // never destroyed
    auto* made = new Simulation;
    const char* asked = std::getenv("AA_HOST_NETWORK");
    if (!asked || !*asked) return made;
    made->on = true;
    if (std::strcmp(asked, "off") == 0) return made;
    std::string_view rest = asked;
    made->state.emplace();
    while (true) {
      const size_t end = rest.find('|');
      made->state->emplace_back(rest.substr(0, end));
      if (end == std::string_view::npos) return made;
      rest.remove_prefix(end + 1);
    }
  }();
  return *s;
}

void WINAPI interface_changed(PVOID, PMIB_IPINTERFACE_ROW, MIB_NOTIFICATION_TYPE) { ++g_changes; }
void WINAPI address_changed(PVOID, PMIB_UNICASTIPADDRESS_ROW, MIB_NOTIFICATION_TYPE) { ++g_changes; }
void WINAPI route_changed(PVOID, PMIB_IPFORWARD_ROW2, MIB_NOTIFICATION_TYPE) { ++g_changes; }
void WINAPI hint_changed(PVOID, ConnectivityHint) { ++g_changes; }

// Asks Windows for its changes, once.
void listen() {
  static std::atomic<bool> listening{false};
  if (listening.exchange(true)) return;
  HANDLE handle = nullptr;  // kept by Windows for the life of the process
  const auto check = [](const char* what, DWORD result) {
    if (result != NO_ERROR) log::warn("ConnectivityService", std::string(what) + " : erreur " + std::to_string(result) + ", changements non suivis");
  };
  // TRUE: Windows calls each at once, a first time.
  check("NotifyIpInterfaceChange", NotifyIpInterfaceChange(AF_UNSPEC, interface_changed, nullptr, TRUE, &handle));
  check("NotifyUnicastIpAddressChange", NotifyUnicastIpAddressChange(AF_UNSPEC, address_changed, nullptr, TRUE, &handle));
  check("NotifyRouteChange2", NotifyRouteChange2(AF_UNSPEC, route_changed, nullptr, TRUE, &handle));
  using Notify = DWORD(WINAPI*)(void(WINAPI*)(PVOID, ConnectivityHint), PVOID, BOOLEAN, HANDLE*);
  if (const auto notify = iphlpapi<Notify>("NotifyNetworkConnectivityHintChange")) {
    check("NotifyNetworkConnectivityHintChange", notify(hint_changed, nullptr, TRUE, &handle));
  }
  ++g_changes;  // what changed before is not told: the state is read once more
}

}  // namespace

int64_t host_network_changes() {
  listen();
  return g_changes;
}

std::optional<std::vector<std::string>> host_network_state() {
  {
    std::lock_guard<std::mutex> guard(simulation().lock);
    if (simulation().on) return simulation().state;
  }
  return windows_state();
}

void register_host_network(rt::NativeRegistry& r) {
  const char* service = "Laa/host/services/ConnectivityService;";
  r.bind(service, "nativeState", "()[Ljava/lang/String;", [](Runtime& rt, NativeArgs&) -> uint64_t {
    std::optional<Lines> lines;
    rt.run_blocking([&] { lines = host_network_state(); });
    if (!lines) return rt::ret_obj(kNull);
    const Handle array = rt.new_array("[Ljava/lang/String;", int32_t(lines->size()));
    rt::GlobalRef keep(rt, array);
    for (size_t i = 0; i < lines->size(); ++i) {
      const uint32_t line = rt.new_string_utf8((*lines)[i]);
      std::memcpy(rt.array(array, "String[]").data.data() + i * 4, &line, 4);
    }
    return rt::ret_obj(array);
  });
  r.bind(service, "nativeAwaitChange", "(JJ)J", [](Runtime& rt, NativeArgs& a) -> uint64_t {
    constexpr int64_t kSlice = 250'000'000;  // parked, not blocked: the end of the process does not wait for this thread
    listen();
    const int64_t seen = a.i64(0), timeout = a.i64(2);  // milliseconds, 0: none
    const auto start = std::chrono::steady_clock::now();
    int64_t last = seen;
    while (true) {
      const int64_t changes = g_changes;
      if (changes != seen && changes == last) return rt::ret_long(changes);
      if (timeout > 0 && changes == seen && std::chrono::steady_clock::now() - start >= std::chrono::milliseconds(timeout)) {
        return rt::ret_long(seen);
      }
      last = changes;
      rt.park_current(false, kSlice);
    }
  });
  r.bind(service, "nativeSimulate", "(Z[Ljava/lang/String;)V", [](Runtime& rt, NativeArgs& a) -> uint64_t {
    std::optional<Lines> state;
    if (a.h(1) != kNull) {
      state.emplace();
      const auto& array = rt.array(a.h(1), "String[]");
      for (size_t i = 0; i < array.data.size() / 4; ++i) {
        uint32_t line = 0;
        std::memcpy(&line, array.data.data() + i * 4, 4);
        state->push_back(rt.string_utf8(line));
      }
    }
    {
      std::lock_guard<std::mutex> guard(simulation().lock);
      simulation().on = a.z(0);
      simulation().state = std::move(state);
    }
    ++g_changes;
    return 0;
  });
}

}  // namespace aa::bridge
