// The PC's network as ConnectivityService reads it (framework-bridge/host_network.cpp), on the machine that runs the
// tests: what it says of the interface of the default route is what NetworkInterface says of it, and Windows calls the
// functions that count its changes. Nothing here can unplug a cable: the changes themselves are played by the e2e
// process-connectivity.
#include <chrono>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <map>
#include <string>
#include <thread>
#include <vector>

#include "bionic/bionic.h"
#include "framework-bridge/internal.h"
#include "test.h"

using namespace aa;

namespace {

std::vector<std::string> words(const std::string& line) {
  std::vector<std::string> out;
  for (size_t at = 0; at <= line.size();) {
    const size_t end = line.find(' ', at);
    out.push_back(line.substr(at, end - at));
    if (end == std::string::npos) break;
    at = end + 1;
  }
  return out;
}

int prefix_length(const std::vector<uint8_t>& mask) {
  int bits = 0;
  for (uint8_t b : mask) {
    for (; b & 0x80; b = uint8_t(b << 1)) ++bits;
  }
  return bits;
}

}  // namespace

TEST(host_network_is_the_default_routes_interface) {
  const auto state = bridge::host_network_state();
  if (!state) {
    std::printf("  aucune route par défaut sur cette machine\n");
    return;
  }
  std::map<std::string, std::vector<std::vector<std::string>>> facts;
  for (const std::string& line : *state) {
    std::vector<std::string> f = words(line);
    const std::string what = f[0];
    CHECK(f.size() >= 2 && !f[1].empty());
    facts[what].push_back(std::move(f));
  }
  CHECK_EQ(facts["interface"].size(), 1u);
  CHECK_EQ(facts["hint"].size(), 1u);
  CHECK(!facts["address"].empty());
  CHECK(!facts["gateway4"].empty() || !facts["gateway6"].empty());
  const auto& itf = facts["interface"][0];
  CHECK_EQ(itf.size(), 4u);
  CHECK(std::atoi(itf[2].c_str()) >= 576);
  const auto& hint = facts["hint"][0];
  CHECK_EQ(hint.size(), 4u);
  CHECK(std::atoi(hint[1].c_str()) >= 0 && std::atoi(hint[1].c_str()) <= 5);
  CHECK(std::atoi(hint[2].c_str()) >= 0 && std::atoi(hint[2].c_str()) <= 3);

  // NetworkInterface has the interface, with as many addresses of each prefix length.
  if (bridge::native_interface_name(uint32_t(std::strtoul(itf[3].c_str(), nullptr, 10))).empty()) return;  // a tunnel
  bool found = false;
  for (const auto& i : bridge::native_interfaces()) {
    if (i.name != itf[1]) continue;
    found = true;
    std::map<std::string, int> theirs, ours;
    for (const auto& a : i.addresses) {
      ++theirs[(a.addr.size() > 16 ? "6/" : "4/") + std::to_string(prefix_length(std::vector<uint8_t>(
                   a.netmask.begin() + (a.addr.size() > 16 ? 8 : 4), a.netmask.begin() + (a.addr.size() > 16 ? 24 : 8))))];
    }
    for (const auto& a : facts["address"]) {
      const size_t slash = a[1].find('/');
      CHECK(slash != std::string::npos);
      ++ours[(a[1].find(':') != std::string::npos ? "6/" : "4/") + a[1].substr(slash + 1)];
    }
    for (const auto& [kind, count] : ours) {
      if (theirs[kind] < count) std::printf("  %s : %d adresses, NetworkInterface en a %d\n", kind.c_str(), count, theirs[kind]);
      CHECK(theirs[kind] >= count);
    }
  }
  CHECK(found);
}

TEST(host_network_hears_windows) {
  // Each registration is told once at first (interfaces, addresses, routes, connectivity), and one is counted for what
  // came before.
  int64_t changes = 0;
  for (int i = 0; i < 100 && changes < 4; ++i) {
    changes = bridge::host_network_changes();
    if (changes < 4) std::this_thread::sleep_for(std::chrono::milliseconds(20));
  }
  CHECK(changes >= 4);
}
