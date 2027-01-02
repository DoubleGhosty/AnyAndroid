#pragma once

// The process that tests/native/elf/ndk_network.c expects, in both architectures: its name servers, the first of which
// nobody listens on, the second a small server of ".test" names, and what each function needs besides.
#include <winsock2.h>
#include <ws2tcpip.h>

#include <atomic>
#include <cstdint>
#include <string>
#include <thread>
#include <vector>

#include "bionic/bionic.h"
#include "common/linux_net.h"
#include "test.h"

namespace aa::test {

class DnsServer {
 public:
  DnsServer() {
    ::aa::linuxnet::ensure_winsock();
    // A port that is free for both. Windows gives the ports of each protocol in order, and may keep some hundreds in a row
    // of the other for itself (Hyper-V; netsh int ipv4 show excludedportrange): each chooses in turn.
    for (int tries = 0; tries < 40 && !port_; ++tries) {
      sockaddr_in at{};
      at.sin_family = AF_INET;
      at.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
      int size = sizeof at;
      streams_ = ::socket(AF_INET, SOCK_STREAM, 0), datagrams_ = ::socket(AF_INET, SOCK_DGRAM, 0);
      const SOCKET first = tries % 2 ? datagrams_ : streams_, second = tries % 2 ? streams_ : datagrams_;
      if (!::bind(first, reinterpret_cast<sockaddr*>(&at), size) && !getsockname(first, reinterpret_cast<sockaddr*>(&at), &size) &&
          !::bind(second, reinterpret_cast<sockaddr*>(&at), size) && !::listen(streams_, 4)) {
        port_ = ntohs(at.sin_port);
      } else {
        closesocket(streams_), closesocket(datagrams_);
      }
    }
    if (port_) thread_ = std::thread([this] { serve(); });
  }
  ~DnsServer() {
    stop_ = true;
    if (thread_.joinable()) thread_.join();
    if (port_) closesocket(streams_), closesocket(datagrams_);
  }
  DnsServer(const DnsServer&) = delete;
  DnsServer& operator=(const DnsServer&) = delete;
  uint16_t port() const { return port_; }

 private:
  using Bytes = std::vector<uint8_t>;

  static Bytes answer(const Bytes& query, bool stream) {
    std::string name;
    size_t at = 12;
    while (at < query.size() && query[at]) {
      name.append(reinterpret_cast<const char*>(&query[at]) + 1, query[at]).push_back('.');
      at += size_t(query[at]) + 1;
    }
    const size_t question = at + 5;
    if (query.size() < question) return {};
    Bytes out(query.begin(), query.begin() + int64_t(question));
    out[2] = 0x81, out[3] = 0x80;  // an answer, recursion asked for and available
    auto record = [&](uint8_t type, const Bytes& data) {
      const Bytes head = {0xc0, 12, 0, type, 0, 1, 0, 0, 1, 0, uint8_t(data.size() >> 8), uint8_t(data.size())};
      out.insert(out.end(), head.begin(), head.end());
      out.insert(out.end(), data.begin(), data.end());
      ++out[7];
    };
    if (name == "missing.test.") out[3] |= 3;       // NXDOMAIN
    else if (name == "broken.test.") out[3] |= 2;   // SERVFAIL
    else if (name == "large.test." && !stream) out[2] |= 2;  // truncated
    else if (name == "large.test.") for (int i = 0; i < 4; ++i) record(16, Bytes(201, 200));
    else record(1, {192, 0, 2, 7});
    if (name == "stray.test." && !stream) out[0] ^= 0xff;
    return out;
  }
  void serve() {
    while (!stop_) {
      WSAPOLLFD p[2] = {{datagrams_, POLLRDNORM, 0}, {streams_, POLLRDNORM, 0}};
      if (WSAPoll(p, 2, 20) <= 0) continue;
      if (p[0].revents) {
        Bytes query(4096);
        sockaddr_in from{};
        int length = sizeof from;
        const int n = ::recvfrom(datagrams_, reinterpret_cast<char*>(query.data()), int(query.size()), 0, reinterpret_cast<sockaddr*>(&from), &length);
        if (n > 12) {
          query.resize(size_t(n));
          Bytes reply = answer(query, false);
          const auto send = [&] {
            ::sendto(datagrams_, reinterpret_cast<const char*>(reply.data()), int(reply.size()), 0, reinterpret_cast<sockaddr*>(&from), length);
          };
          send();
          if (reply.size() > 1 && reply[0] != query[0]) reply[0] = query[0], send();  // the right one after the stray one
        }
      }
      if (p[1].revents) {
        const SOCKET s = ::accept(streams_, nullptr, nullptr);
        Bytes query(4096);
        size_t got = 0;
        while (got < 2 || got < 2 + (size_t(query[0]) << 8 | query[1])) {
          const int n = ::recv(s, reinterpret_cast<char*>(query.data() + got), int(query.size() - got), 0);
          if (n <= 0) break;
          got += size_t(n);
        }
        if (got > 14) {
          Bytes reply = answer(Bytes(query.begin() + 2, query.begin() + int64_t(got)), true);
          const uint8_t size[2] = {uint8_t(reply.size() >> 8), uint8_t(reply.size())};
          reply.insert(reply.begin(), size, size + 2);
          ::send(s, reinterpret_cast<const char*>(reply.data()), int(reply.size()), 0);
        }
        closesocket(s);
      }
    }
  }

  SOCKET streams_ = INVALID_SOCKET, datagrams_ = INVALID_SOCKET;
  uint16_t port_ = 0;
  std::atomic<bool> stop_{false};
  std::thread thread_;
};

// Runs the functions of ndk_network.c with `call`: those that failed, with the line of the check.
template <typename Call>
std::string network_failures(Call call) {
  DnsServer server;
  CHECK(server.port() != 0);
  // A port that was just closed: nobody listens there.
  uint16_t closed;
  {
    DnsServer gone;
    closed = gone.port();
  }
  const auto address = [](uint16_t port) { return std::vector<uint8_t>{2, 0, uint8_t(port >> 8), uint8_t(port), 127, 0, 0, 1, 0, 0, 0, 0, 0, 0, 0, 0}; };
  std::string failed;
  for (const std::string name : {"bindings", "tags", "addresses", "queries", "malformed_queries", "one_server", "nobody_answers", "no_server", "no_permission"}) {
    bionic::Process& p = bionic::process();
    p.internet = name != "no_permission";
    p.name_servers = [=, live = server.port()]() -> std::vector<std::vector<uint8_t>> {
      if (name == "no_server") return {};
      if (name == "nobody_answers") return {address(closed)};
      if (name == "one_server") return {address(live)};
      return {address(closed), address(live)};
    };
    if (const int line = call(name.c_str())) failed += name + " " + std::to_string(line) + " ";
  }
  return failed;
}

}  // namespace aa::test
