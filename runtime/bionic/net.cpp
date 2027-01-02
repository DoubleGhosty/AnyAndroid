// sys/socket.h, poll.h, netdb.h and arpa/inet.h of the .so on Winsock (G4). A socket is a
// descriptor of the process's VFS, as the libcore's are: these shims make AF_INET and AF_INET6
// sockets of their own, and send to, receive from and poll the libcore's too (through
// vfs::OpenFile::host_socket). Calls that wait (connect, accept, recv, poll...) run without the
// process's lock. bionic's structures are converted where Winsock's differ (AF_INET6 is 10,
// SOL_SOCKET 1, the SO_* options, struct linger, timeouts as struct timeval, addrinfo's layout).
// Without the INTERNET permission socket() fails with EPERM and getaddrinfo with EAI_NODATA,
// as Android's netd client refuses them. Names are looked up in the image's /system/etc/hosts first,
// then by Windows' resolver, as the libcore does.
// pipe and pipe2 make a pair of loopback sockets (Windows has no pipe that WSAPoll waits on), as
// the libcore's pipes and OpenJDK's Windows PipeImpl. AF_UNIX sockets are the libcore's
// (Process::unix_sockets); without a runtime there is only socketpair, a pair of loopback sockets
// whose SOCK_SEQPACKET keeps no record boundaries.
// Not here yet: AF_NETLINK sockets (EAFNOSUPPORT), the libcore's traffic accounting of these sockets.
#include <winsock2.h>
#include <ws2tcpip.h>

#include <algorithm>
#include <atomic>
#include <chrono>
#include <cstdlib>
#include <cstring>
#include <map>
#include <memory>
#include <mutex>
#include <span>
#include <string>
#include <vector>

#include "bionic/files.h"
#include "bionic/internal.h"
#include "common/clock.h"
#include "common/linux_net.h"
#include "vfs/inotify.h"

namespace aa::bionic {

namespace {

namespace lx = ::aa::linuxnet::lx;
using ::aa::linuxnet::ensure_winsock;
using ::aa::linuxnet::linux_errno;

constexpr int kONonblock = 04000;
constexpr int kMsgNosignal = 0x4000, kMsgWaitall = 0x100, kMsgTrunc = 0x20;
constexpr int kEaiSystem = 11, kENOTSOCK_ = 88;

class Socket final : public vfs::OpenFile {
 public:
  Socket(SOCKET s, int family, int type, int protocol, bool pipe = false)
      : family_(family), type_(type), protocol_(protocol), pipe_(pipe), handle_(s) {}
  ~Socket() override { closesocket(handle_); }
  vfs::VStat stat() override {
    vfs::VStat st;
    st.type = pipe_ ? vfs::NodeType::kFifo : vfs::NodeType::kSocket;
    st.mode = pipe_ ? 010600 : 0140777;
    return st;
  }
  size_t read(uint64_t, std::span<uint8_t> out) override {
    int n = ::recv(handle_, reinterpret_cast<char*>(out.data()), int(out.size()), 0);
    if (n == SOCKET_ERROR) throw vfs::VfsError{linux_errno(WSAGetLastError()), "recv"};
    return size_t(n);
  }
  size_t write(uint64_t, std::span<const uint8_t> data) override {
    int n = ::send(handle_, reinterpret_cast<const char*>(data.data()), int(data.size()), 0);
    if (n == SOCKET_ERROR) throw vfs::VfsError{linux_errno(WSAGetLastError(), true), "send"};
    return size_t(n);
  }
  void truncate(uint64_t) override { throw vfs::VfsError{kEINVAL, "ftruncate"}; }
  bool seekable() const override { return false; }
  intptr_t host_socket() const override { return intptr_t(handle_); }
  std::optional<SocketKind> socket_kind() const override {
    return pipe_ ? std::nullopt : std::optional(SocketKind{family_, type_, protocol_});
  }

  const int family_, type_, protocol_;  // Linux values
  const bool pipe_;
  std::atomic<bool> nonblocking{false};

 private:
  SOCKET handle_;
};

// The socket behind a descriptor, kept alive while it is used; ENOTSOCK or EBADF otherwise.
struct Held {
  std::shared_ptr<vfs::OpenFile> file;
  SOCKET s = INVALID_SOCKET;
  Socket* ours = nullptr;
};
bool hold(int fd, Held& h) {
  if (fd >= 0 && fd <= 2) return set_errno(kENOTSOCK_), false;
  h.file = on_vfs<std::shared_ptr<vfs::OpenFile>>(nullptr, [&](vfs::Vfs& v) { return v.open_file(fd); });
  if (!h.file) return false;  // EBADF
  intptr_t s = h.file->host_socket();
  if (s < 0) return set_errno(kENOTSOCK_), false;
  h.s = SOCKET(s);
  h.ours = dynamic_cast<Socket*>(h.file.get());
  return true;
}

int wsa_fail(bool sending = false) { return fail(linux_errno(WSAGetLastError(), sending)); }

#ifndef SIO_UDP_CONNRESET
#define SIO_UDP_CONNRESET _WSAIOW(IOC_VENDOR, 12)
#endif
// Whether a datagram socket hears that nobody listens where it sent: on Linux, once it is connected.
void hear_unreachable(SOCKET s, bool on) {
  BOOL report = on;
  DWORD returned = 0;
  WSAIoctl(s, SIO_UDP_CONNRESET, &report, sizeof report, nullptr, 0, &returned, nullptr, nullptr);
}
// The errno of a failed transfer: that of a datagram nobody listens for is ECONNREFUSED on Linux.
int transfer_fail(const Held& h, int e, bool sending) {
  if (h.ours && h.ours->type_ == lx::kSockDgram) {
    if (e == WSAECONNRESET) return fail(lx::kECONNREFUSED);
    if (e == WSAENOTCONN && sending) return fail(89);  // EDESTADDRREQ
  }
  if (sending && (e == WSAECONNRESET || e == WSAECONNABORTED || e == WSAESHUTDOWN) && h.file->stat().type == vfs::NodeType::kFifo) {
    return fail(lx::kEPIPE);  // a pipe nobody reads any more
  }
  return fail(linux_errno(e, sending));
}

// A Winsock call on the socket of a descriptor. One that Java made never blocks for Windows, whatever its descriptor does:
// the wait is then here.
template <typename Call>
auto transfer(const Held& h, int flags, bool sending, Call call) {
  using Clock = std::chrono::steady_clock;
  const int64_t limit = (flags & lx::kMsgDontwait) ? 0 : h.file->host_socket_wait(sending);
  const Clock::time_point end = Clock::now() + std::chrono::microseconds(std::max<int64_t>(limit, 0));
  for (;;) {
    const auto r = call();
    if (r != decltype(r)(SOCKET_ERROR) || limit == 0 || WSAGetLastError() != WSAEWOULDBLOCK) return r;
    int wait = -1;
    if (limit > 0) {
      wait = int(std::chrono::ceil<std::chrono::milliseconds>(end - Clock::now()).count());
      if (wait <= 0) {
        WSASetLastError(WSAEWOULDBLOCK);
        return r;
      }
    }
    WSAPOLLFD p{h.s, SHORT(sending ? POLLWRNORM : POLLRDNORM), 0};
    WSAPoll(&p, 1, wait);
  }
}

// send(2): a call that may wait ends once everything is sent.
int64_t send_bytes(const Held& h, const void* buf, size_t n, int flags, int windows_flags) {
  const bool waits = !(flags & lx::kMsgDontwait) && h.file->host_socket_wait(true) != 0;
  size_t done = 0;
  do {
    const int r = transfer(h, flags, true, [&] { return ::send(h.s, static_cast<const char*>(buf) + done, int(n - done), windows_flags); });
    if (r == SOCKET_ERROR) return done ? int64_t(done) : transfer_fail(h, WSAGetLastError(), true);
    done += size_t(r);
  } while (waits && done < n);
  return int64_t(done);
}

int install(std::shared_ptr<Socket> sock, int flags) {
  if (flags & kONonblock) {
    u_long on = 1;
    ioctlsocket(SOCKET(sock->host_socket()), FIONBIO, &on);
    sock->nonblocking = true;
  }
  return on_vfs(-1, [&](vfs::Vfs& v) { return v.install(sock, vfs::kO_RDWR | (flags & (kONonblock | vfs::kO_CLOEXEC)), "socket:"); });
}

// sockaddr between bionic and Winsock: same layouts, the family numbers differ (AF_INET6).
bool to_win(const void* addr, uint32_t len, sockaddr_storage& out, int& out_len) {
  if (!addr || len < 2 || len > sizeof(out)) return false;
  std::memset(&out, 0, sizeof out);
  std::memcpy(&out, addr, len);
  uint16_t family;
  std::memcpy(&family, addr, 2);
  int w = ::aa::linuxnet::win_family(family);
  if (w < 0) return false;
  out.ss_family = ADDRESS_FAMILY(w);
  out_len = int(len);
  return true;
}
// Linux sends what is for 0.0.0.0 or :: to this machine.
void this_machine(sockaddr_storage& to) {
  if (to.ss_family == AF_INET) {
    auto& a = reinterpret_cast<sockaddr_in&>(to).sin_addr;
    if (a.s_addr == htonl(INADDR_ANY)) a.s_addr = htonl(INADDR_LOOPBACK);
  } else if (to.ss_family == AF_INET6) {
    auto& a = reinterpret_cast<sockaddr_in6&>(to).sin6_addr;
    if (IN6_IS_ADDR_UNSPECIFIED(&a)) a = in6addr_loopback;
  }
}
void to_linux(const sockaddr* sa, int sa_len, void* addr, uint32_t* len) {
  if (!addr || !len) return;
  sockaddr_storage tmp{};
  std::memcpy(&tmp, sa, size_t(std::min<int>(sa_len, sizeof tmp)));
  uint16_t family = uint16_t(::aa::linuxnet::linux_family(tmp.ss_family));
  std::memcpy(&tmp, &family, 2);
  std::memcpy(addr, &tmp, std::min<size_t>(*len, size_t(sa_len)));
  *len = uint32_t(sa_len);
}

// --- AF_UNIX: the libcore's sockets (Process::unix_sockets) -------------------------------------

const UnixSockets& ux() { return process().unix_sockets; }
bool is_unix_fd(int fd) { return fd > 2 && ux().is_unix && ux().is_unix(fd); }
// A hook's result: itself, or -1 with errno for a negative one.
int64_t unix_result(int64_t r) { return r < 0 ? fail(int(-r)) : r; }

// sockaddr_un (family AF_UNIX, then sun_path): the name as Linux reports it, its length 2 plus
// the name's (a path keeps its terminating NUL, an abstract name its leading one).
std::string sun_path_of(const void* addr, uint32_t len) {
  if (!addr || len <= 2) return {};
  return std::string(static_cast<const char*>(addr) + 2, std::min<size_t>(len - 2, 108));
}
void write_sun(const std::string& name, void* addr, uint32_t* len) {
  if (!addr || !len) return;
  uint8_t buf[110] = {};
  uint16_t family = uint16_t(lx::kAfUnix);
  std::memcpy(buf, &family, 2);
  size_t n = std::min<size_t>(name.size(), 108);
  std::memcpy(buf + 2, name.data(), n);
  std::memcpy(addr, buf, std::min<size_t>(*len, 2 + n));
  *len = uint32_t(2 + n);
}

// --- Sockets -------------------------------------------------------------------------------------

// A descriptor the libcore's functions made, marked as SOCK_CLOEXEC (O_CLOEXEC) asks.
int close_on_exec(int fd, int flags) {
  if (fd >= 0 && (flags & vfs::kO_CLOEXEC)) done([&](vfs::Vfs& v) { v.set_close_on_exec(fd, true); });
  return fd;
}

int AA_SYSV bi_socket(int domain, int type, int protocol) {
  int flags = type & (kONonblock | 02000000);
  type &= ~(kONonblock | 02000000);
  if (domain == lx::kAfUnix && ux().socket) {  // no INTERNET permission needed
    if (protocol != 0 && protocol != lx::kAfUnix) return fail(lx::kEPROTONOSUPPORT);
    return close_on_exec(int(unix_result(ux().socket(type, flags & kONonblock))), flags);
  }
  if (domain != lx::kAfInet && domain != lx::kAfInet6) return fail(lx::kEAFNOSUPPORT);
  if (!process().internet) return fail(kEPERM);
  if (type != lx::kSockStream && type != lx::kSockDgram && type != lx::kSockRaw) return fail(lx::kEPROTONOSUPPORT);
  ensure_winsock();
  SOCKET s = ::socket(::aa::linuxnet::win_family(domain), type, protocol);
  if (s == INVALID_SOCKET) return wsa_fail();
  if (type == lx::kSockDgram) hear_unreachable(s, false);
  return install(std::make_shared<Socket>(s, domain, type, protocol), flags);
}

int AA_SYSV bi_bind(int fd, const void* addr, uint32_t len) {
  if (is_unix_fd(fd)) return int(unix_result(ux().bind(fd, sun_path_of(addr, len))));
  Held h;
  if (!hold(fd, h)) return -1;
  sockaddr_storage ss;
  int n;
  if (!to_win(addr, len, ss, n)) return fail(lx::kEAFNOSUPPORT);
  // Linux keeps the ports below 1024 for root (CAP_NET_BIND_SERVICE).
  if (const int port = ntohs(reinterpret_cast<sockaddr_in*>(&ss)->sin_port); port && port < 1024) return fail(kEACCES);
  const int e = ::aa::linuxnet::bind_socket(h.s, reinterpret_cast<sockaddr*>(&ss), n);
  return e ? fail(linux_errno(e)) : 0;
}

int AA_SYSV bi_connect(int fd, const void* addr, uint32_t len) {
  if (is_unix_fd(fd)) return int(unix_result(ux().connect(fd, sun_path_of(addr, len))));
  Held h;
  if (!hold(fd, h)) return -1;
  sockaddr_storage ss;
  int n;
  if (!to_win(addr, len, ss, n)) return fail(lx::kEAFNOSUPPORT);
  const bool datagrams = h.ours && h.ours->type_ == lx::kSockDgram;
  if (datagrams && ss.ss_family == AF_UNSPEC) {  // no peer any more: Windows' connect to no address
    ss = {};
    ss.ss_family = ADDRESS_FAMILY(::aa::linuxnet::win_family(h.ours->family_));
    n = ss.ss_family == AF_INET ? int(sizeof(sockaddr_in)) : int(sizeof(sockaddr_in6));
    ::connect(h.s, reinterpret_cast<sockaddr*>(&ss), n);
    hear_unreachable(h.s, false);
    return 0;
  }
  this_machine(ss);
  if (::connect(h.s, reinterpret_cast<sockaddr*>(&ss), n) == SOCKET_ERROR) {
    int e = WSAGetLastError();
    return fail(e == WSAEWOULDBLOCK ? lx::kEINPROGRESS : linux_errno(e));
  }
  if (datagrams) hear_unreachable(h.s, true);
  return 0;
}

int AA_SYSV bi_listen(int fd, int backlog) {
  if (is_unix_fd(fd)) return int(unix_result(ux().listen(fd, backlog)));
  Held h;
  if (!hold(fd, h)) return -1;
  return ::listen(h.s, backlog) == SOCKET_ERROR ? wsa_fail() : 0;
}

int AA_SYSV bi_accept4(int fd, void* addr, uint32_t* len, int flags) {
  if (is_unix_fd(fd)) {
    std::string peer;
    int r = close_on_exec(int(unix_result(ux().accept(fd, flags & kONonblock, &peer))), flags);
    if (r >= 0) write_sun(peer, addr, len);
    return r;
  }
  Held h;
  if (!hold(fd, h)) return -1;
  sockaddr_storage ss{};
  int n = sizeof ss;
  SOCKET c = transfer(h, 0, false, [&] { return ::accept(h.s, reinterpret_cast<sockaddr*>(&ss), &n); });
  if (c == INVALID_SOCKET) return wsa_fail();
  // A socket accepted from a non-blocking one is non-blocking on Windows, not on Linux.
  u_long off = 0;
  ioctlsocket(c, FIONBIO, &off);
  to_linux(reinterpret_cast<sockaddr*>(&ss), n, addr, len);
  int family = h.ours ? h.ours->family_ : ::aa::linuxnet::linux_family(ss.ss_family);
  return install(std::make_shared<Socket>(c, family, lx::kSockStream, 0), flags);
}
int AA_SYSV bi_accept(int fd, void* addr, uint32_t* len) { return bi_accept4(fd, addr, len, 0); }

// MSG_DONTWAIT on a blocking socket: non-blocking for this call. One of Java's always is.
struct DontWait {
  SOCKET s;
  bool active = false;
  DontWait(SOCKET sock, int flags, const Held& h) : s(sock) {
    if ((flags & lx::kMsgDontwait) && h.ours && !h.ours->nonblocking) {
      u_long on = 1;
      active = ioctlsocket(s, FIONBIO, &on) == 0;
    }
  }
  ~DontWait() {
    if (active) {
      u_long off = 0;
      ioctlsocket(s, FIONBIO, &off);
    }
  }
};
int win_flags(int flags) {
  return (flags & lx::kMsgOob ? MSG_OOB : 0) | (flags & lx::kMsgPeek ? MSG_PEEK : 0) |
         (flags & lx::kMsgDontroute ? MSG_DONTROUTE : 0) | (flags & kMsgWaitall ? MSG_WAITALL : 0);
}

int64_t AA_SYSV bi_sendto(int fd, const void* buf, size_t n, int flags, const void* addr, uint32_t len) {
  if (is_unix_fd(fd)) {
    std::string to = sun_path_of(addr, len);
    return unix_result(ux().send(fd, {{buf, n}}, addr ? &to : nullptr, {}, flags));
  }
  Held h;
  if (!hold(fd, h)) return -1;
  DontWait dw(h.s, flags, h);
  sockaddr_storage ss;
  int sl = 0;
  if (addr && !to_win(addr, len, ss, sl)) return fail(lx::kEAFNOSUPPORT);
  if (addr) this_machine(ss);
  if (!addr) return send_bytes(h, buf, n, flags, win_flags(flags));
  const int r = transfer(h, flags, true, [&] {
    return ::sendto(h.s, static_cast<const char*>(buf), int(n), win_flags(flags), reinterpret_cast<sockaddr*>(&ss), sl);
  });
  return r == SOCKET_ERROR ? transfer_fail(h, WSAGetLastError(), true) : r;
}
int64_t AA_SYSV bi_send(int fd, const void* buf, size_t n, int flags) { return bi_sendto(fd, buf, n, flags, nullptr, 0); }

int64_t AA_SYSV bi_recvfrom(int fd, void* buf, size_t n, int flags, void* addr, uint32_t* len) {
  if (is_unix_fd(fd)) {
    std::string from;
    int64_t r = unix_result(ux().receive(fd, {{buf, n}}, &from, nullptr, nullptr, flags));
    if (r >= 0) write_sun(from, addr, len);
    return r;
  }
  Held h;
  if (!hold(fd, h)) return -1;
  DontWait dw(h.s, flags, h);
  sockaddr_storage ss{};
  int sl = sizeof ss;
  const int r = transfer(h, flags, false, [&] {
    return ::recvfrom(h.s, static_cast<char*>(buf), int(n), win_flags(flags), addr ? reinterpret_cast<sockaddr*>(&ss) : nullptr,
                      addr ? &sl : nullptr);
  });
  if (r == SOCKET_ERROR) {
    int e = WSAGetLastError();
    if (e == WSAEMSGSIZE) return int64_t(n);  // a datagram cut to the buffer, as Linux returns it
    return transfer_fail(h, e, false);
  }
  if (addr) to_linux(reinterpret_cast<sockaddr*>(&ss), sl, addr, len);
  return r;
}
int64_t AA_SYSV bi_recvfrom_chk(int fd, void* buf, size_t n, size_t size, int flags, void* addr, uint32_t* len) {
  check_access("recvfrom", "write into", n, size);
  return bi_recvfrom(fd, buf, n, flags, addr, len);
}
int64_t AA_SYSV bi_sendto_chk(int fd, const void* buf, size_t n, size_t size, int flags, const void* addr, uint32_t len) {
  check_access("sendto", "read from", n, size);
  return bi_sendto(fd, buf, n, flags, addr, len);
}
int64_t AA_SYSV bi_recv(int fd, void* buf, size_t n, int flags) { return bi_recvfrom(fd, buf, n, flags, nullptr, nullptr); }

// bionic's struct msghdr and iovec on LP64; for AF_UNIX, SCM_RIGHTS in the control data (struct
// cmsghdr: size_t cmsg_len, int level, int type, then the data at 8 bytes).
struct Iovec {
  void* base;
  size_t len;
};
struct Msghdr {
  void* name;
  uint32_t namelen;
  Iovec* iov;
  size_t iovlen;
  void* control;
  size_t controllen;
  int flags;
};
std::vector<WSABUF> buffers(const Msghdr* m) {
  std::vector<WSABUF> b;
  for (size_t i = 0; i < m->iovlen; ++i) b.push_back(WSABUF{ULONG(m->iov[i].len), static_cast<char*>(m->iov[i].base)});
  return b;
}
constexpr size_t kCmsgHeader = 16;
size_t cmsg_align(size_t n) { return (n + 7) & ~size_t(7); }
int64_t AA_SYSV bi_sendmsg(int fd, const Msghdr* m, int flags) {
  if (is_unix_fd(fd)) {
    UnixSockets::In data;
    for (size_t i = 0; i < m->iovlen; ++i) data.emplace_back(m->iov[i].base, m->iov[i].len);
    std::vector<int> fds;
    const uint8_t* c = static_cast<const uint8_t*>(m->control);
    for (size_t at = 0; c && at + kCmsgHeader <= m->controllen;) {
      uint64_t clen;
      int32_t level, type;
      std::memcpy(&clen, c + at, 8);
      std::memcpy(&level, c + at + 8, 4);
      std::memcpy(&type, c + at + 12, 4);
      if (clen < kCmsgHeader || at + clen > m->controllen) return fail(kEINVAL);
      if (level == 1 && type == 1) {  // SOL_SOCKET, SCM_RIGHTS
        for (size_t k = 0; k < (clen - kCmsgHeader) / 4; ++k) {
          int32_t f;
          std::memcpy(&f, c + at + kCmsgHeader + 4 * k, 4);
          fds.push_back(f);
        }
      }
      at += cmsg_align(size_t(clen));
    }
    std::string to = sun_path_of(m->name, m->namelen);
    return unix_result(ux().send(fd, data, m->name ? &to : nullptr, fds, flags));
  }
  Held h;
  if (!hold(fd, h)) return -1;
  DontWait dw(h.s, flags, h);
  auto b = buffers(m);
  sockaddr_storage ss;
  int sl = 0;
  if (m->name && !to_win(m->name, m->namelen, ss, sl)) return fail(lx::kEAFNOSUPPORT);
  if (m->name) this_machine(ss);
  DWORD sent = 0;
  if (transfer(h, flags, true, [&] {
        return WSASendTo(h.s, b.data(), DWORD(b.size()), &sent, DWORD(win_flags(flags)),
                         m->name ? reinterpret_cast<sockaddr*>(&ss) : nullptr, sl, nullptr, nullptr);
      }) == SOCKET_ERROR) {
    return transfer_fail(h, WSAGetLastError(), true);
  }
  return int64_t(sent);
}
int64_t AA_SYSV bi_recvmsg(int fd, Msghdr* m, int flags) {
  if (is_unix_fd(fd)) {
    UnixSockets::Out data;
    for (size_t i = 0; i < m->iovlen; ++i) data.emplace_back(m->iov[i].base, m->iov[i].len);
    std::string from;
    std::vector<int> fds;
    bool truncated = false;
    int64_t r = unix_result(ux().receive(fd, data, &from, &fds, &truncated, flags));
    if (r < 0) return r;
    m->flags = truncated ? kMsgTrunc : 0;
    if (m->name) write_sun(from, m->name, &m->namelen);
    // The descriptors received in one SCM_RIGHTS message, as many as fit (MSG_CTRUNC, the others
    // closed, as Linux does).
    size_t fit = 0;
    if (!fds.empty() && m->control && m->controllen >= kCmsgHeader) fit = std::min(fds.size(), (m->controllen - kCmsgHeader) / 4);
    constexpr int kMsgCmsgCloexec = 0x40000000;
    if (flags & kMsgCmsgCloexec) {
      for (size_t k = 0; k < fit; ++k) close_on_exec(fds[k], vfs::kO_CLOEXEC);
    }
    for (size_t k = fit; k < fds.size(); ++k) on_vfs(0, [&](vfs::Vfs& v) { v.close(fds[k]); return 0; });
    if (fit < fds.size()) m->flags |= 8;  // MSG_CTRUNC
    if (fit > 0) {
      uint8_t* c = static_cast<uint8_t*>(m->control);
      uint64_t clen = kCmsgHeader + 4 * fit;
      int32_t level = 1, type = 1;
      std::memcpy(c, &clen, 8);
      std::memcpy(c + 8, &level, 4);
      std::memcpy(c + 12, &type, 4);
      for (size_t k = 0; k < fit; ++k) std::memcpy(c + kCmsgHeader + 4 * k, &fds[k], 4);
      m->controllen = std::min(m->controllen, cmsg_align(size_t(clen)));
    } else {
      m->controllen = 0;
    }
    return r;
  }
  Held h;
  if (!hold(fd, h)) return -1;
  DontWait dw(h.s, flags, h);
  auto b = buffers(m);
  sockaddr_storage ss{};
  int sl = sizeof ss;
  DWORD got = 0, wflags = DWORD(win_flags(flags));
  m->flags = 0;
  if (transfer(h, flags, false, [&] {
        return WSARecvFrom(h.s, b.data(), DWORD(b.size()), &got, &wflags, m->name ? reinterpret_cast<sockaddr*>(&ss) : nullptr,
                           m->name ? &sl : nullptr, nullptr, nullptr);
      }) == SOCKET_ERROR) {
    int e = WSAGetLastError();
    if (e != WSAEMSGSIZE) return transfer_fail(h, e, false);
    m->flags |= kMsgTrunc;
    for (const auto& w : b) got += w.len;
  }
  if (m->name) to_linux(reinterpret_cast<sockaddr*>(&ss), sl, m->name, &m->namelen);
  m->controllen = 0;
  return int64_t(got);
}

// sendmmsg, recvmmsg: several messages in a call, as the kernel's loops (net/socket.c). An error after the first
// message ends the call, which gives the number done. The time limit is looked at after each message.
struct Mmsghdr {
  Msghdr header;
  uint32_t length;
};
static_assert(sizeof(Mmsghdr) == 64);
int AA_SYSV bi_sendmmsg(int fd, Mmsghdr* m, unsigned count, int flags) {
  unsigned done = 0;
  for (; done < std::min(count, 1024u); ++done) {
    const int64_t r = bi_sendmsg(fd, &m[done].header, flags);
    if (r < 0) return done ? int(done) : -1;
    m[done].length = uint32_t(r);
  }
  return int(done);
}
int AA_SYSV bi_recvmmsg(int fd, Mmsghdr* m, unsigned count, int flags, int64_t* timeout) {
  constexpr int kDontWait = 0x40, kWaitForOne = 0x10000;
  if (timeout && (timeout[0] < 0 || uint64_t(timeout[1]) >= 1000000000)) return fail(kEINVAL);
  const uint64_t start = GetTickCount64();
  const uint64_t limit = timeout ? uint64_t(std::min<int64_t>(timeout[0], INT32_MAX)) * 1000 + uint64_t(timeout[1]) / 1000000 : 0;
  unsigned done = 0;
  while (done < std::min(count, 1024u)) {
    const int64_t r = bi_recvmsg(fd, &m[done].header, flags & ~kWaitForOne);
    if (r < 0) return done ? int(done) : -1;
    m[done++].length = uint32_t(r);
    if (flags & kWaitForOne) flags |= kDontWait;
    if (timeout) {
      const uint64_t left = limit - std::min(limit, GetTickCount64() - start);
      timeout[0] = int64_t(left / 1000), timeout[1] = int64_t(left % 1000) * 1000000;
      if (!left) break;
    }
  }
  return int(done);
}

int AA_SYSV bi_shutdown(int fd, int how) {
  Held h;
  if (!hold(fd, h)) return -1;
  if (how < 0 || how > 2) return fail(kEINVAL);
  return ::shutdown(h.s, how) == SOCKET_ERROR ? wsa_fail() : 0;
}

int name_of(int fd, void* addr, uint32_t* len, bool peer) {
  if (is_unix_fd(fd)) {
    std::string name;
    int r = int(unix_result(ux().name(fd, peer, &name)));
    if (r == 0) write_sun(name, addr, len);
    return r;
  }
  Held h;
  if (!hold(fd, h)) return -1;
  sockaddr_storage ss{};
  int sl = sizeof ss;
  int r = peer ? ::getpeername(h.s, reinterpret_cast<sockaddr*>(&ss), &sl) : ::getsockname(h.s, reinterpret_cast<sockaddr*>(&ss), &sl);
  if (r == SOCKET_ERROR) return wsa_fail();
  to_linux(reinterpret_cast<sockaddr*>(&ss), sl, addr, len);
  return 0;
}
int AA_SYSV bi_getsockname(int fd, void* addr, uint32_t* len) { return name_of(fd, addr, len, false); }
int AA_SYSV bi_getpeername(int fd, void* addr, uint32_t* len) { return name_of(fd, addr, len, true); }

// setsockopt and getsockopt: int options through Winsock's equivalents, the timeouts
// (struct timeval) and SO_LINGER converted, SO_TYPE/SO_DOMAIN/SO_PROTOCOL from the socket.
// IP_MTU_DISCOVER and IPV6_MTU_DISCOVER (QUIC sets IP_PMTUDISC_DO: datagrams never fragmented):
// Windows 10 has them with other values (PMTUD_STATE: NOT_SET 0, DO 1, DONT 2, PROBE 3). WANT is
// Windows' default (NOT_SET); INTERFACE and OMIT set DF as DO does.
bool is_mtu_discover(int level, int option) {
  return (level == lx::kIpprotoIp && option == lx::kIpMtuDiscover) || (level == lx::kIpprotoIpv6 && option == lx::kIpv6MtuDiscover);
}
int win_pmtud(int32_t linux_mode) {
  switch (linux_mode) {
    case 0: return IP_PMTUDISC_DONT;
    case 1: return IP_PMTUDISC_NOT_SET;
    case 2: case 4: case 5: return IP_PMTUDISC_DO;
    case 3: return IP_PMTUDISC_PROBE;
    default: return -1;
  }
}
int32_t linux_pmtud(DWORD win_mode) {
  switch (win_mode) {
    case IP_PMTUDISC_DONT: return 0;
    case IP_PMTUDISC_DO: return 2;
    case IP_PMTUDISC_PROBE: return 3;
    default: return 1;  // NOT_SET: the system's choice, as WANT
  }
}

int AA_SYSV bi_setsockopt(int fd, int level, int option, const void* value, uint32_t len) {
  Held h;
  if (!hold(fd, h)) return -1;
  if (!h.file->socket_kind()) return fail(kENOTSOCK_);
  if (level == lx::kSolSocket && (option == lx::kSoRcvtimeo || option == lx::kSoSndtimeo)) {
    if (len < 16) return fail(kEINVAL);
    int64_t tv[2];
    std::memcpy(tv, value, 16);
    DWORD ms = DWORD(tv[0] * 1000 + tv[1] / 1000);
    int name = option == lx::kSoRcvtimeo ? SO_RCVTIMEO : SO_SNDTIMEO;
    return setsockopt(h.s, SOL_SOCKET, name, reinterpret_cast<const char*>(&ms), sizeof ms) ? wsa_fail() : 0;
  }
  if (level == lx::kSolSocket && option == lx::kSoLinger) {
    if (len < 8) return fail(kEINVAL);
    int32_t l[2];
    std::memcpy(l, value, 8);
    linger w{u_short(l[0] != 0), u_short(l[1])};
    return setsockopt(h.s, SOL_SOCKET, SO_LINGER, reinterpret_cast<const char*>(&w), sizeof w) ? wsa_fail() : 0;
  }
  if (level == lx::kSolSocket && option == lx::kSoReuseport) return fail(lx::kENOPROTOOPT);
  if (is_mtu_discover(level, option)) {
    if (len < 4) return fail(kEINVAL);
    int32_t mode;
    std::memcpy(&mode, value, 4);
    int win = win_pmtud(mode);
    if (win < 0) return fail(kEINVAL);
    DWORD d = DWORD(win);
    return setsockopt(h.s, level == lx::kIpprotoIp ? IPPROTO_IP : IPPROTO_IPV6,
                      level == lx::kIpprotoIp ? IP_MTU_DISCOVER : IPV6_MTU_DISCOVER, reinterpret_cast<const char*>(&d),
                      sizeof d) ? wsa_fail() : 0;
  }
  auto w = ::aa::linuxnet::win_option(level, option);
  if (!w) return fail(lx::kENOPROTOOPT);
  int32_t v = 0;
  if (len >= 4) std::memcpy(&v, value, 4);
  else if (len == 1) v = *static_cast<const uint8_t*>(value);
  else return fail(kEINVAL);
  DWORD d = DWORD(v);
  return setsockopt(h.s, w->level, w->name, reinterpret_cast<const char*>(&d), sizeof d) ? wsa_fail() : 0;
}

int AA_SYSV bi_getsockopt(int fd, int level, int option, void* value, uint32_t* len) {
  Held h;
  if (!hold(fd, h)) return -1;
  auto put_int = [&](int32_t v) {
    if (*len < 4) return fail(kEINVAL);
    std::memcpy(value, &v, 4);
    *len = 4;
    return 0;
  };
  // AF_UNIX: its own type, family and protocol; SO_PEERCRED, the peer being a socket of this
  // process: the process's pid and uid once connected, else pid 0 and the overflow ids (65534),
  // as Linux reports an unconnected socket.
  if (level == lx::kSolSocket && is_unix_fd(fd)) {
    constexpr int kSoPeercred = 17;
    switch (option) {
      case lx::kSoType: return put_int(int32_t(unix_result(ux().type(fd))));
      case lx::kSoDomain: return put_int(lx::kAfUnix);
      case lx::kSoProtocol: return put_int(0);
      case kSoPeercred: {
        if (*len < 12) return fail(kEINVAL);
        std::string peer;
        bool connected = ux().name(fd, true, &peer) == 0;
        int32_t cred[3] = {connected ? int32_t(GetCurrentProcessId()) : 0, connected ? process().uid : 65534,
                           connected ? process().uid : 65534};
        std::memcpy(value, cred, 12);
        *len = 12;
        return 0;
      }
      default: break;  // the others through the loopback socket
    }
  }
  const auto kind = h.file->socket_kind();
  if (!kind) return fail(kENOTSOCK_);
  if (level == lx::kSolSocket) {
    switch (option) {
      case lx::kSoType: return put_int(kind->type);
      case lx::kSoDomain: return put_int(kind->domain);
      case lx::kSoProtocol:
        if (kind->protocol || kind->domain == lx::kAfUnix) return put_int(kind->protocol);
        return put_int(kind->type == lx::kSockDgram ? IPPROTO_UDP : IPPROTO_TCP);
      case lx::kSoError: {
        int e = 0, n = sizeof e;
        getsockopt(h.s, SOL_SOCKET, SO_ERROR, reinterpret_cast<char*>(&e), &n);
        return put_int(e ? linux_errno(e) : 0);
      }
      case lx::kSoRcvtimeo:
      case lx::kSoSndtimeo: {
        DWORD ms = 0;
        int n = sizeof ms;
        getsockopt(h.s, SOL_SOCKET, option == lx::kSoRcvtimeo ? SO_RCVTIMEO : SO_SNDTIMEO, reinterpret_cast<char*>(&ms), &n);
        if (*len < 16) return fail(kEINVAL);
        int64_t tv[2] = {int64_t(ms / 1000), int64_t(ms % 1000) * 1000};
        std::memcpy(value, tv, 16);
        *len = 16;
        return 0;
      }
      case lx::kSoLinger: {
        linger w{};
        int n = sizeof w;
        if (getsockopt(h.s, SOL_SOCKET, SO_LINGER, reinterpret_cast<char*>(&w), &n)) return wsa_fail();
        if (*len < 8) return fail(kEINVAL);
        int32_t l[2] = {w.l_onoff ? 1 : 0, w.l_linger};
        std::memcpy(value, l, 8);
        *len = 8;
        return 0;
      }
      default: break;
    }
  }
  if (is_mtu_discover(level, option)) {
    DWORD m = 0;
    int n = sizeof m;
    if (getsockopt(h.s, level == lx::kIpprotoIp ? IPPROTO_IP : IPPROTO_IPV6,
                   level == lx::kIpprotoIp ? IP_MTU_DISCOVER : IPV6_MTU_DISCOVER, reinterpret_cast<char*>(&m), &n)) {
      return wsa_fail();
    }
    return put_int(linux_pmtud(m));
  }
  auto w = ::aa::linuxnet::win_option(level, option);
  if (!w) return fail(lx::kENOPROTOOPT);
  DWORD v = 0;
  int n = sizeof v;
  if (getsockopt(h.s, w->level, w->name, reinterpret_cast<char*>(&v), &n) == SOCKET_ERROR) return wsa_fail();
  if (n == 1) v &= 0xff;
  return put_int(int32_t(v));
}

// Two connected loopback sockets: a listener on 127.0.0.1, connected to, accepted, closed.
bool loopback_pair(int type, SOCKET out[2]) {
  ensure_winsock();
  if (type == lx::kSockDgram) {
    SOCKET a = ::socket(AF_INET, SOCK_DGRAM, 0), b = ::socket(AF_INET, SOCK_DGRAM, 0);
    sockaddr_in sa{};
    sa.sin_family = AF_INET;
    sa.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
    int n = sizeof sa;
    sockaddr_in na{}, nb{};
    bool ok = a != INVALID_SOCKET && b != INVALID_SOCKET && !::bind(a, reinterpret_cast<sockaddr*>(&sa), n) &&
              !::bind(b, reinterpret_cast<sockaddr*>(&sa), n) && !getsockname(a, reinterpret_cast<sockaddr*>(&na), &n) &&
              (n = sizeof nb, !getsockname(b, reinterpret_cast<sockaddr*>(&nb), &n)) &&
              !::connect(a, reinterpret_cast<sockaddr*>(&nb), sizeof nb) && !::connect(b, reinterpret_cast<sockaddr*>(&na), sizeof na);
    if (!ok) {
      if (a != INVALID_SOCKET) closesocket(a);
      if (b != INVALID_SOCKET) closesocket(b);
      return false;
    }
    out[0] = a;
    out[1] = b;
    return true;
  }
  SOCKET listener = ::socket(AF_INET, SOCK_STREAM, 0);
  if (listener == INVALID_SOCKET) return false;
  sockaddr_in sa{};
  sa.sin_family = AF_INET;
  sa.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
  int n = sizeof sa;
  SOCKET a = INVALID_SOCKET, b = INVALID_SOCKET;
  if (!::bind(listener, reinterpret_cast<sockaddr*>(&sa), n) && !getsockname(listener, reinterpret_cast<sockaddr*>(&sa), &n) &&
      !::listen(listener, 1)) {
    a = ::socket(AF_INET, SOCK_STREAM, 0);
    if (a != INVALID_SOCKET && !::connect(a, reinterpret_cast<sockaddr*>(&sa), n)) b = ::accept(listener, nullptr, nullptr);
  }
  closesocket(listener);
  if (b == INVALID_SOCKET) {
    if (a != INVALID_SOCKET) closesocket(a);
    return false;
  }
  BOOL nodelay = TRUE;
  setsockopt(a, IPPROTO_TCP, TCP_NODELAY, reinterpret_cast<const char*>(&nodelay), sizeof nodelay);
  setsockopt(b, IPPROTO_TCP, TCP_NODELAY, reinterpret_cast<const char*>(&nodelay), sizeof nodelay);
  out[0] = a;
  out[1] = b;
  return true;
}

int make_pair(int type, int flags, int fds[2], bool pipe, int family) {
  SOCKET s[2];
  if (!loopback_pair(type, s)) return wsa_fail();
  int a = install(std::make_shared<Socket>(s[0], family, type, 0, pipe), flags);
  if (a < 0) {
    closesocket(s[1]);
    return -1;
  }
  int b = install(std::make_shared<Socket>(s[1], family, type, 0, pipe), flags);
  if (b < 0) {
    on_vfs(0, [&](vfs::Vfs& v) {
      v.close(a);
      return 0;
    });
    return -1;
  }
  fds[0] = a;
  fds[1] = b;
  return 0;
}
int AA_SYSV bi_socketpair(int domain, int type, int protocol, int fds[2]) {
  if (domain == lx::kAfUnix && ux().socketpair) {
    if (protocol != 0 && protocol != lx::kAfUnix) return fail(lx::kEPROTONOSUPPORT);
    const int flags = type & (kONonblock | 02000000);
    const int r = int(unix_result(ux().socketpair(type & ~flags, flags & kONonblock, fds)));
    if (r == 0) close_on_exec(fds[0], flags), close_on_exec(fds[1], flags);
    return r;
  }
  int flags = type & (kONonblock | 02000000);
  type &= ~(kONonblock | 02000000);
  if (domain != lx::kAfUnix) return fail(lx::kEAFNOSUPPORT);  // AF_UNIX only, as on Linux
  if (type != lx::kSockStream && type != lx::kSockDgram && type != lx::kSockSeqpacket) return fail(lx::kEPROTONOSUPPORT);
  return make_pair(type == lx::kSockDgram ? lx::kSockDgram : lx::kSockStream, flags, fds, false, lx::kAfUnix);
}
int AA_SYSV bi_pipe2(int fds[2], int flags) { return make_pair(lx::kSockStream, flags, fds, true, lx::kAfUnix); }
int AA_SYSV bi_pipe(int fds[2]) { return bi_pipe2(fds, 0); }

// poll: sockets (ours and the libcore's) through WSAPoll; other open descriptors are always
// ready; a closed one POLLNVAL. A negative fd is ignored.
struct Pollfd {
  int fd;
  int16_t events, revents;
};
int poll_descriptors(Pollfd* fds, uint64_t nfds, int64_t timeout, const uint64_t* mask) {
  std::vector<Held> held(nfds);
  std::vector<WSAPOLLFD> w;
  std::vector<size_t> which;
  int ready = 0;
  int saved = error_number();
  for (uint64_t i = 0; i < nfds; ++i) {
    fds[i].revents = 0;
    if (fds[i].fd < 0) continue;
    if (fds[i].fd <= 2) {
      fds[i].revents = int16_t(fds[i].events & (lx::kPollIn | lx::kPollOut));
    } else if (hold(fds[i].fd, held[i])) {
      WSAPOLLFD p{};
      p.fd = held[i].s;
      p.events = ::aa::linuxnet::to_wsa_events(fds[i].events);
      w.push_back(p);
      which.push_back(i);
      continue;
    } else if (error_number() == kENOTSOCK_) {
      fds[i].revents = int16_t(fds[i].events & (lx::kPollIn | lx::kPollOut | lx::kPollRdnorm | lx::kPollWrnorm));
    } else {
      fds[i].revents = lx::kPollNval;
    }
    if (fds[i].revents) ++ready;
  }
  error_number() = saved;
  const int sockets = wait_with_mask(mask, ready ? 0 : timeout, [&](int milliseconds) {
    if (w.empty()) {
      if (milliseconds) Sleep(DWORD(milliseconds));
      return 0;
    }
    if (WSAPoll(w.data(), ULONG(w.size()), milliseconds) == SOCKET_ERROR) return wsa_fail();
    int count = 0;
    for (size_t k = 0; k < w.size(); ++k) {
      Pollfd& p = fds[which[k]];
      p.revents = ::aa::linuxnet::from_wsa_events(w[k].revents, p.events);
      if (p.revents) ++count;
    }
    return count;
  });
  return sockets < 0 ? -1 : ready + sockets;
}
int AA_SYSV bi_poll(Pollfd* fds, uint64_t nfds, int timeout) {
  return poll_descriptors(fds, nfds, timeout < 0 ? -1 : int64_t(timeout) * 1000000, nullptr);
}
// A struct timespec as nanoseconds, -1 for none (null, or beyond centuries); false when invalid.
bool wait_time(const int64_t* t, int64_t* out) {
  *out = -1;
  if (!t) return true;
  if (t[0] < 0 || t[1] < 0 || t[1] >= 1000000000) return false;
  if (t[0] < INT64_MAX / 1000000000) *out = t[0] * 1000000000 + t[1];
  return true;
}
int AA_SYSV bi_ppoll(Pollfd* fds, uint64_t nfds, const int64_t* timeout, const uint64_t* mask) {
  int64_t wait;
  if (!wait_time(timeout, &wait)) return fail(kEINVAL);
  return poll_descriptors(fds, nfds, wait, mask);
}
void check_poll(const char* function, uint64_t nfds, size_t size) {
  if (size / sizeof(Pollfd) < nfds) {
    fortify_fatal(std::string(function) + ": " + std::to_string(size / sizeof(Pollfd)) + "-element pollfd array too small for " +
                  std::to_string(uint32_t(nfds)) + " fds");
  }
}
int AA_SYSV bi_poll_chk(Pollfd* fds, uint64_t nfds, int timeout, size_t size) {
  check_poll("poll", nfds, size);
  return bi_poll(fds, nfds, timeout);
}
int AA_SYSV bi_ppoll_chk(Pollfd* fds, uint64_t nfds, const int64_t* timeout, const uint64_t* mask, size_t size) {
  check_poll("ppoll", nfds, size);
  return bi_ppoll(fds, nfds, timeout, mask);
}
int AA_SYSV bi_ppoll64_chk(Pollfd* fds, uint64_t nfds, const int64_t* timeout, const uint64_t* mask, size_t size) {
  check_poll("ppoll64", nfds, size);
  return bi_ppoll(fds, nfds, timeout, mask);
}

// select on Linux's fd_set (1024 bits), through poll.
int select_descriptors(int nfds, uint64_t* readfds, uint64_t* writefds, uint64_t* exceptfds, int64_t timeout, const uint64_t* mask) {
  if (nfds < 0) return fail(kEINVAL);
  std::vector<Pollfd> p;
  auto in = [](uint64_t* set, int fd) { return set && (set[fd / 64] >> (fd % 64)) & 1; };
  for (int fd = 0; fd < nfds && fd < 1024; ++fd) {
    int16_t ev = int16_t((in(readfds, fd) ? lx::kPollIn : 0) | (in(writefds, fd) ? lx::kPollOut : 0));
    if (ev || in(exceptfds, fd)) p.push_back(Pollfd{fd, ev, 0});
  }
  int r = poll_descriptors(p.data(), p.size(), timeout, mask);
  if (r < 0) return r;  // the sets are left as they were
  for (uint64_t* set : {readfds, writefds, exceptfds}) {
    if (set) std::memset(set, 0, size_t(nfds + 63) / 64 * 8);
  }
  int count = 0;
  for (const Pollfd& e : p) {
    if (e.revents & lx::kPollNval) return fail(kEBADF);
    if (readfds && (e.events & lx::kPollIn) && (e.revents & (lx::kPollIn | lx::kPollHup | lx::kPollErr))) {
      readfds[e.fd / 64] |= 1ull << (e.fd % 64), ++count;
    }
    if (writefds && (e.events & lx::kPollOut) && (e.revents & (lx::kPollOut | lx::kPollErr))) {
      writefds[e.fd / 64] |= 1ull << (e.fd % 64), ++count;
    }
  }
  return count;
}
int AA_SYSV bi_select(int nfds, uint64_t* readfds, uint64_t* writefds, uint64_t* exceptfds, int64_t* timeout) {
  int64_t wait = -1;
  if (timeout) {
    if (timeout[0] < 0 || timeout[1] < 0) return fail(kEINVAL);
    const int64_t seconds = timeout[0] + timeout[1] / 1000000;
    if (seconds < INT64_MAX / 1000000000) wait = seconds * 1000000000 + timeout[1] % 1000000 * 1000;
  }
  const int64_t start = clock::monotonic_nanos();
  const int r = select_descriptors(nfds, readfds, writefds, exceptfds, wait, nullptr);
  if (wait >= 0) {  // what is left of it, as Linux leaves
    const int64_t left = std::max<int64_t>(0, wait - (clock::monotonic_nanos() - start)) / 1000;
    timeout[0] = left / 1000000;
    timeout[1] = left % 1000000;
  }
  return r;
}
int AA_SYSV bi_pselect(int nfds, uint64_t* readfds, uint64_t* writefds, uint64_t* exceptfds, const int64_t* timeout,
                       const uint64_t* mask) {
  int64_t wait;
  if (!wait_time(timeout, &wait)) return fail(kEINVAL);
  return select_descriptors(nfds, readfds, writefds, exceptfds, wait, mask);
}
// FORTIFY's fd_set helpers (bionic's __FD_SET_chk...): the bit, after __check_fd_set.
void check_fd_set(const char* function, int fd, size_t set_size) {
  const std::string name = function;
  if (fd < 0) fortify_fatal(name + ": file descriptor " + std::to_string(fd) + " < 0");
  if (fd >= 1024) fortify_fatal(name + ": file descriptor " + std::to_string(fd) + " >= FD_SETSIZE 1024");
  if (set_size < 128) fortify_fatal(name + ": set size " + std::to_string(set_size) + " is too small to be an fd_set");
}
void AA_SYSV bi_fd_set_chk(int fd, uint64_t* set, size_t size) {
  check_fd_set("FD_SET", fd, size);
  set[fd / 64] |= 1ull << (fd % 64);
}
void AA_SYSV bi_fd_clr_chk(int fd, uint64_t* set, size_t size) {
  check_fd_set("FD_CLR", fd, size);
  set[fd / 64] &= ~(1ull << (fd % 64));
}
int AA_SYSV bi_fd_isset_chk(int fd, const uint64_t* set, size_t size) {
  check_fd_set("FD_ISSET", fd, size);
  return (set[fd / 64] >> (fd % 64)) & 1;
}

// --- Names (netdb.h) -----------------------------------------------------------------------------

// bionic's struct addrinfo on LP64.
struct Addrinfo {
  int flags, family, socktype, protocol;
  uint32_t addrlen;
  char* canonname;
  void* addr;
  Addrinfo* next;
};
static_assert(sizeof(Addrinfo) == 48);

// The image's /system/etc/hosts: the addresses of `node` of `family` (AF_UNSPEC: both).
std::vector<sockaddr_storage> hosts_lookup(const std::string& node, int win_family) {
  std::vector<sockaddr_storage> found;
  for (const HostsEntry& e : hosts_entries()) {
    const int family = ::aa::linuxnet::win_family(e.family);
    if (win_family != AF_UNSPEC && win_family != family) continue;
    if (std::none_of(e.names.begin(), e.names.end(), [&](const std::string& name) { return !_stricmp(name.c_str(), node.c_str()); })) continue;
    sockaddr_storage ss{};
    ss.ss_family = ADDRESS_FAMILY(family);
    if (family == AF_INET) std::memcpy(&reinterpret_cast<sockaddr_in*>(&ss)->sin_addr, e.address, 4);
    else std::memcpy(&reinterpret_cast<sockaddr_in6*>(&ss)->sin6_addr, e.address, 16);
    found.push_back(ss);
  }
  return found;
}

Addrinfo* new_entry(const sockaddr* sa, int sa_len, int socktype, int protocol, int flags) {
  auto* a = static_cast<Addrinfo*>(std::calloc(1, sizeof(Addrinfo) + size_t(sa_len)));
  if (!a) return nullptr;
  a->flags = flags;
  a->family = ::aa::linuxnet::linux_family(sa->sa_family);
  a->socktype = socktype;
  a->protocol = protocol;
  a->addrlen = uint32_t(sa_len);
  a->addr = a + 1;
  uint32_t len = uint32_t(sa_len);
  to_linux(sa, sa_len, a->addr, &len);
  return a;
}

void AA_SYSV bi_freeaddrinfo(Addrinfo* a) {
  while (a) {
    Addrinfo* next = a->next;
    std::free(a->canonname);
    std::free(a);
    a = next;
  }
}

int AA_SYSV bi_getaddrinfo(const char* node, const char* service, const Addrinfo* hints, Addrinfo** result) {
  *result = nullptr;
  int family = hints ? hints->family : lx::kAfUnspec;
  int socktype = hints ? hints->socktype : 0, protocol = hints ? hints->protocol : 0, flags = hints ? hints->flags : 0;
  int wf = ::aa::linuxnet::win_family(family);
  if (wf < 0) return lx::kEaiFamily;
  if (node && !process().internet) {
    in6_addr probe;
    if (inet_pton(AF_INET, node, &probe) != 1 && inet_pton(AF_INET6, node, &probe) != 1) return lx::kEaiNodata;
  }
  ensure_winsock();
  uint16_t port = 0;
  if (service) port = uint16_t(std::strtoul(service, nullptr, 10));
  // The image's hosts file first.
  if (node && !(flags & 4 /* AI_NUMERICHOST */)) {
    auto found = hosts_lookup(node, wf);
    if (!found.empty()) {
      Addrinfo** tail = result;
      for (auto& ss : found) {
        int len = ss.ss_family == AF_INET ? int(sizeof(sockaddr_in)) : int(sizeof(sockaddr_in6));
        if (ss.ss_family == AF_INET) reinterpret_cast<sockaddr_in*>(&ss)->sin_port = htons(port);
        else reinterpret_cast<sockaddr_in6*>(&ss)->sin6_port = htons(port);
        for (int st : socktype ? std::vector<int>{socktype} : std::vector<int>{lx::kSockStream, lx::kSockDgram}) {
          Addrinfo* a = new_entry(reinterpret_cast<sockaddr*>(&ss), len, st, protocol ? protocol : st == lx::kSockStream ? IPPROTO_TCP : IPPROTO_UDP, flags);
          if (!a) return bi_freeaddrinfo(*result), *result = nullptr, lx::kEaiMemory;
          *tail = a;
          tail = &a->next;
        }
      }
      return 0;
    }
  }
  addrinfo h{};
  h.ai_family = wf;
  h.ai_socktype = socktype;
  h.ai_protocol = protocol;
  h.ai_flags = flags;
  addrinfo* list = nullptr;
  int rc = ::getaddrinfo(node, service, &h, &list);
  if (rc != 0) {
    int e = ::aa::linuxnet::linux_eai(rc);
    if (e == kEaiSystem) set_errno(kEIO);
    return e;
  }
  Addrinfo** tail = result;
  for (addrinfo* p = list; p; p = p->ai_next) {
    Addrinfo* a = new_entry(p->ai_addr, int(p->ai_addrlen), p->ai_socktype, p->ai_protocol, p->ai_flags);
    if (!a) {
      freeaddrinfo(list);
      bi_freeaddrinfo(*result);
      *result = nullptr;
      return lx::kEaiMemory;
    }
    if (p->ai_canonname) a->canonname = strdup(p->ai_canonname);
    *tail = a;
    tail = &a->next;
  }
  freeaddrinfo(list);
  return 0;
}

const char* AA_SYSV bi_gai_strerror(int e) { return ::aa::linuxnet::gai_text(e); }

int AA_SYSV bi_getnameinfo(const void* addr, uint32_t len, char* host, uint32_t hostlen, char* serv, uint32_t servlen, int flags) {
  sockaddr_storage ss;
  int n;
  if (!to_win(addr, len, ss, n)) return lx::kEaiFamily;
  ensure_winsock();
  // The names of the hosts file first: Windows' resolver names this machine for a loopback address.
  if (host && !(flags & 2 /* NI_NUMERICHOST */)) {
    const uint8_t* address = static_cast<const uint8_t*>(addr) + (ss.ss_family == AF_INET ? 4 : 8);
    for (const HostsEntry& e : hosts_entries()) {
      if (e.names.empty() || ::aa::linuxnet::win_family(e.family) != ss.ss_family || std::memcmp(address, e.address, e.family == lx::kAfInet ? 4 : 16)) continue;
      if (e.names[0].size() >= hostlen) return lx::kEaiMemory;
      std::memcpy(host, e.names[0].c_str(), e.names[0].size() + 1);
      host = nullptr;
      hostlen = 0;
      if (!serv || !servlen) return 0;
      break;
    }
  }
  int rc = ::getnameinfo(reinterpret_cast<sockaddr*>(&ss), n, host, DWORD(hostlen), serv, DWORD(servlen), flags);
  return rc ? ::aa::linuxnet::linux_eai(rc) : 0;
}

// --- arpa/inet.h -----------------------------------------------------------------------------------

const char* AA_SYSV bi_inet_ntop(int family, const void* src, char* dst, uint32_t size) {
  int wf = ::aa::linuxnet::win_family(family);
  if (wf != AF_INET && wf != AF_INET6) return set_errno(lx::kEAFNOSUPPORT), nullptr;
  const char* r = ::inet_ntop(wf, src, dst, size);
  if (!r) set_errno(kENOSPC);
  return r;
}
int AA_SYSV bi_inet_pton(int family, const char* src, void* dst) {
  int wf = ::aa::linuxnet::win_family(family);
  if (wf != AF_INET && wf != AF_INET6) return fail(lx::kEAFNOSUPPORT);
  return ::inet_pton(wf, src, dst);
}
// inet_aton (arpa_inet.cpp): one to four numbers, decimal, octal or hexadecimal, the last filling what is left.
int AA_SYSV bi_inet_aton(const char* s, in_addr* out) {
  const int saved = error_number();
  uint64_t parts[4];
  int count = 0;
  bool good = false;
  for (const char* p = s; count < 4;) {
    char* end;
    set_errno(0);
    parts[count++] = parse_integer<uint64_t>(p, &end, 0);
    if (error_number() || end == p || (*end != '.' && *end)) break;
    if ((good = !*end)) break;
    p = end + 1;
  }
  set_errno(saved);
  if (!good) return 0;
  uint32_t result = 0;
  for (int i = 0; i < count - 1; ++i) {
    if (parts[i] > 0xff) return 0;
    result |= uint32_t(parts[i]) << (24 - 8 * i);
  }
  if (parts[count - 1] > (0xffffffffu >> (8 * (count - 1)))) return 0;
  if (out) out->s_addr = htonl(result | uint32_t(parts[count - 1]));
  return 1;
}
uint32_t AA_SYSV bi_inet_addr(const char* s) {
  in_addr a;
  return bi_inet_aton(s, &a) ? a.s_addr : 0xffffffffu;
}
char* AA_SYSV bi_inet_ntoa(in_addr a) {
  thread_local char buf[16];
  ::inet_ntop(AF_INET, &a, buf, sizeof buf);
  return buf;
}
uint32_t AA_SYSV bi_htonl(uint32_t v) { return htonl(v); }
uint16_t AA_SYSV bi_htons(uint16_t v) { return htons(v); }

// gethostname: Android's hostname is "localhost".
int AA_SYSV bi_gethostname(char* name, size_t len) {
  if (len < 10) return fail(36 /* ENAMETOOLONG */);
  std::memcpy(name, "localhost", 10);
  return 0;
}

// --- Network interfaces (ifaddrs.h, net/if.h) ----------------------------------------------------
// The list of Process::interfaces (the libcore's), or lo alone. getifaddrs gives one entry per
// address, without AF_PACKET entries, as bionic does for an application targeting Android 11 or
// later (no RTM_GETLINK).

std::vector<NetInterface> net_interfaces() {
  if (process().interfaces) return process().interfaces();
  NetInterface lo;
  lo.name = "lo";
  lo.index = 1;
  lo.flags = 0x1 | 0x8 | 0x40;  // IFF_UP | IFF_LOOPBACK | IFF_RUNNING
  NetInterface::Address v4;
  v4.addr = {2, 0, 0, 0, 127, 0, 0, 1, 0, 0, 0, 0, 0, 0, 0, 0};
  v4.netmask = {2, 0, 0, 0, 255, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0, 0};
  NetInterface::Address v6;
  v6.addr.assign(28, 0);
  v6.addr[0] = 10;
  v6.addr[23] = 1;
  v6.netmask.assign(28, 0);
  v6.netmask[0] = 10;
  for (int i = 8; i < 24; ++i) v6.netmask[size_t(i)] = 0xff;
  lo.addresses = {v4, v6};
  return {lo};
}

// bionic's struct ifaddrs on LP64 (56 bytes); each entry is one malloc block holding its name and
// addresses, released by freeifaddrs.
struct LinuxIfaddrs {
  LinuxIfaddrs* ifa_next;
  char* ifa_name;
  uint32_t ifa_flags;
  uint32_t padding;
  void* ifa_addr;
  void* ifa_netmask;
  void* ifa_broadaddr;
  void* ifa_data;
};
static_assert(sizeof(LinuxIfaddrs) == 56);

int AA_SYSV bi_getifaddrs(LinuxIfaddrs** out) {
  if (!out) return fail(kEFAULT);
  *out = nullptr;
  LinuxIfaddrs** tail = out;
  for (const NetInterface& itf : net_interfaces()) {
    for (const NetInterface::Address& a : itf.addresses) {
      size_t size = sizeof(LinuxIfaddrs) + 3 * 32 + itf.name.size() + 1;
      auto* node = static_cast<LinuxIfaddrs*>(std::calloc(1, size));
      if (!node) return fail(kENOMEM);
      uint8_t* extra = reinterpret_cast<uint8_t*>(node + 1);
      auto put = [&](const std::vector<uint8_t>& bytes, int slot) -> void* {
        if (bytes.empty()) return nullptr;
        std::memcpy(extra + slot * 32, bytes.data(), std::min<size_t>(bytes.size(), 32));
        return extra + slot * 32;
      };
      node->ifa_addr = put(a.addr, 0);
      node->ifa_netmask = put(a.netmask, 1);
      node->ifa_broadaddr = put(a.broadcast, 2);
      node->ifa_flags = itf.flags;
      node->ifa_name = reinterpret_cast<char*>(extra + 3 * 32);
      std::memcpy(node->ifa_name, itf.name.c_str(), itf.name.size() + 1);
      *tail = node;
      tail = &node->ifa_next;
    }
  }
  return 0;
}
void AA_SYSV bi_freeifaddrs(LinuxIfaddrs* list) {
  while (list) {
    LinuxIfaddrs* next = list->ifa_next;
    std::free(list);
    list = next;
  }
}
// if_nametoindex: 0 and ENODEV for an unknown name; if_indextoname: nullptr and ENXIO.
unsigned AA_SYSV bi_if_nametoindex(const char* name) {
  if (name) {
    for (const NetInterface& itf : net_interfaces()) {
      if (itf.name == name) return unsigned(itf.index);
    }
  }
  set_errno(19);  // ENODEV
  return 0;
}
char* AA_SYSV bi_if_indextoname(unsigned index, char* buf) {
  for (const NetInterface& itf : net_interfaces()) {
    if (unsigned(itf.index) == index) {
      size_t n = std::min<size_t>(itf.name.size(), 15);  // IF_NAMESIZE 16
      std::memcpy(buf, itf.name.data(), n);
      buf[n] = 0;
      return buf;
    }
  }
  set_errno(6);  // ENXIO
  return nullptr;
}

// The open file behind a descriptor (EBADF: nullptr).
std::shared_ptr<vfs::OpenFile> open_file(int fd) {
  if (fd < 0) return set_errno(kEBADF), nullptr;
  return on_vfs<std::shared_ptr<vfs::OpenFile>>(nullptr, [&](vfs::Vfs& v) { return v.open_file(fd); });
}

// --- eventfd (sys/eventfd.h) ----------------------------------------------------------------------
// The 64-bit counter of an eventfd, behind a loopback pair that holds one byte while the counter
// is not zero: poll, epoll and ALooper see the descriptor readable exactly then, through
// WSAPoll on host_socket(). read returns the counter and resets it (EFD_SEMAPHORE: 1, then the
// counter less 1); a read of 0 waits, or fails with EAGAIN when non-blocking; write adds. Not
// done: a write that would overflow fails with EAGAIN even on a blocking eventfd (Linux waits).

constexpr int kEfdSemaphore = 1, kEfdCloexec = 02000000;

// A descriptor whose host socket only signals readiness (eventfd, timerfd): read and write go to
// the file's own read() and write(), never to the socket (socket_read, socket_write), and
// O_NONBLOCK is the file's (socket_status_flags).
struct Counter {
  virtual ~Counter() = default;
  std::atomic<bool> nonblocking{false};
};
class CounterFile : public vfs::OpenFile, public Counter {};

class EventFd final : public CounterFile {
 public:
  EventFd(SOCKET reader, SOCKET writer, bool semaphore) : reader_(reader), writer_(writer), semaphore_(semaphore) {}
  ~EventFd() override {
    closesocket(reader_);
    closesocket(writer_);
  }
  vfs::VStat stat() override {
    vfs::VStat st;
    st.type = vfs::NodeType::kFile;
    st.mode = 0100600;
    return st;
  }
  size_t read(uint64_t, std::span<uint8_t> out) override {
    if (out.size() < 8) throw vfs::VfsError{kEINVAL, "eventfd"};
    for (;;) {
      {
        std::lock_guard<std::mutex> guard(lock_);
        if (counter_ > 0) {
          uint64_t value = semaphore_ ? 1 : counter_;
          counter_ -= value;
          if (counter_ == 0) take_byte();
          std::memcpy(out.data(), &value, 8);
          return 8;
        }
      }
      if (nonblocking) throw vfs::VfsError{kEAGAIN, "eventfd"};
      WSAPOLLFD p{reader_, POLLRDNORM, 0};
      WSAPoll(&p, 1, -1);
    }
  }
  size_t write(uint64_t, std::span<const uint8_t> data) override {
    if (data.size() < 8) throw vfs::VfsError{kEINVAL, "eventfd"};
    uint64_t value;
    std::memcpy(&value, data.data(), 8);
    if (value == UINT64_MAX) throw vfs::VfsError{kEINVAL, "eventfd"};
    add(value);
    return 8;
  }
  void add(uint64_t value) {
    std::lock_guard<std::mutex> guard(lock_);
    if (UINT64_MAX - 1 - counter_ < value) throw vfs::VfsError{kEAGAIN, "eventfd"};
    bool was_zero = counter_ == 0;
    counter_ += value;
    if (was_zero && counter_ > 0) {
      char one = 1;
      ::send(writer_, &one, 1, 0);
    }
  }
  void truncate(uint64_t) override { throw vfs::VfsError{kEINVAL, "ftruncate"}; }
  bool seekable() const override { return false; }
  intptr_t host_socket() const override { return intptr_t(reader_); }

 private:
  // The byte the counter's first increment sent, which may still be on its way.
  void take_byte() {
    char byte;
    while (::recv(reader_, &byte, 1, 0) != 1) {
      WSAPOLLFD p{reader_, POLLRDNORM, 0};
      WSAPoll(&p, 1, -1);
    }
  }

  std::mutex lock_;
  uint64_t counter_ = 0;
  SOCKET reader_, writer_;
  const bool semaphore_;
};

int AA_SYSV bi_eventfd(unsigned initval, int flags) {
  if (flags & ~(kEfdSemaphore | kEfdCloexec | kONonblock)) return fail(kEINVAL);
  SOCKET s[2];
  if (!loopback_pair(lx::kSockStream, s)) return wsa_fail();
  auto e = std::make_shared<EventFd>(s[0], s[1], (flags & kEfdSemaphore) != 0);
  e->nonblocking = (flags & kONonblock) != 0;
  if (initval) e->add(initval);
  return on_vfs(-1, [&](vfs::Vfs& v) { return v.install(e, vfs::kO_RDWR | (flags & (kONonblock | kEfdCloexec)), "anon_inode:[eventfd]"); });
}
int AA_SYSV bi_eventfd_read(int fd, uint64_t* value) { return fd_read(fd, value, 8) == 8 ? 0 : -1; }
int AA_SYSV bi_eventfd_write(int fd, uint64_t value) { return fd_write(fd, &value, 8) == 8 ? 0 : -1; }

// --- inotify (sys/inotify.h) ----------------------------------------------------------------------
// The VFS's instance (vfs/inotify.h), behind a loopback pair that holds one byte while events wait.

class WatchFd final : public vfs::InotifyFile, public Counter {
 public:
  WatchFd(SOCKET reader, SOCKET writer) : reader_(reader), writer_(writer) {}
  ~WatchFd() override {
    closesocket(reader_);
    closesocket(writer_);
  }
  size_t read(uint64_t offset, std::span<uint8_t> out) override {
    for (;;) {
      try {
        return InotifyFile::read(offset, out);
      } catch (const vfs::VfsError& e) {
        if (e.err != kEAGAIN || nonblocking) throw;
      }
      WSAPOLLFD p{reader_, POLLRDNORM, 0};
      WSAPoll(&p, 1, -1);
    }
  }
  intptr_t host_socket() const override { return intptr_t(reader_); }

 private:
  void readiness(bool readable) override {
    char byte = 1;
    if (readable) {
      ::send(writer_, &byte, 1, 0);
      return;
    }
    while (::recv(reader_, &byte, 1, 0) != 1) {  // it may still be on its way
      WSAPOLLFD p{reader_, POLLRDNORM, 0};
      WSAPoll(&p, 1, -1);
    }
  }
  const SOCKET reader_, writer_;
};

int AA_SYSV bi_inotify_init1(int flags) {
  if (flags & ~(kONonblock | kEfdCloexec)) return fail(kEINVAL);
  SOCKET s[2];
  if (!loopback_pair(lx::kSockStream, s)) return wsa_fail();
  auto w = std::make_shared<WatchFd>(s[0], s[1]);
  w->nonblocking = (flags & kONonblock) != 0;
  return on_vfs(-1, [&](vfs::Vfs& v) { return int(v.inotify_init(flags, w)); });
}
int AA_SYSV bi_inotify_init() { return bi_inotify_init1(0); }
int AA_SYSV bi_inotify_add_watch(int fd, const char* path, uint32_t mask) {
  if (!path) return fail(kEFAULT);
  return on_vfs(-1, [&](vfs::Vfs& v) { return int(v.inotify_add_watch(fd, absolute(path), mask)); });
}
int AA_SYSV bi_inotify_rm_watch(int fd, int watch) {
  return on_vfs(-1, [&](vfs::Vfs& v) { return v.inotify_rm_watch(fd, watch), 0; });
}

// --- timerfd (sys/timerfd.h) ----------------------------------------------------------------------
// A timer of Windows' thread pool counts the expirations, behind a loopback pair that holds one byte
// while the count is not zero (as an eventfd): poll, epoll and ALooper see the descriptor readable
// once it expired. read returns the count and resets it (EAGAIN or a wait when it is zero);
// timerfd_settime arms (relative, or TFD_TIMER_ABSTIME on the timer's clock), rearms with
// it_interval, disarms with a zero it_value, and resets the count, as Linux does. Clocks:
// CLOCK_REALTIME, CLOCK_MONOTONIC and CLOCK_BOOTTIME (the monotonic clock here); the *_ALARM
// clocks need CAP_WAKE_ALARM, which an application lacks (EPERM). Not done:
// TFD_TIMER_CANCEL_ON_SET (accepted; the wall clock is never set while the process runs).

constexpr int kClockRealtime = 0, kClockMonotonic = 1, kClockBoottime = 7, kClockRealtimeAlarm = 8,
              kClockBoottimeAlarm = 9;
constexpr int kTfdTimerAbstime = 1, kTfdTimerCancelOnSet = 2;

struct Itimerspec {
  int64_t interval_sec, interval_nsec, value_sec, value_nsec;
};

class TimerFd final : public CounterFile {
 public:
  TimerFd(SOCKET reader, SOCKET writer, int clock) : reader_(reader), writer_(writer), clock_(clock) {
    timer_ = CreateThreadpoolTimer(&TimerFd::expired, this, nullptr);
  }
  ~TimerFd() override {
    if (timer_) {
      SetThreadpoolTimer(timer_, nullptr, 0, 0);
      WaitForThreadpoolTimerCallbacks(timer_, TRUE);
      CloseThreadpoolTimer(timer_);
    }
    closesocket(reader_);
    closesocket(writer_);
  }
  bool ok() const { return timer_ != nullptr; }
  vfs::VStat stat() override {
    vfs::VStat st;
    st.type = vfs::NodeType::kFile;
    st.mode = 0100600;
    return st;
  }
  size_t read(uint64_t, std::span<uint8_t> out) override {
    if (out.size() < 8) throw vfs::VfsError{kEINVAL, "timerfd"};
    for (;;) {
      {
        std::lock_guard<std::mutex> guard(lock_);
        if (ticks_ > 0) {
          uint64_t value = ticks_;
          ticks_ = 0;
          take_byte();
          std::memcpy(out.data(), &value, 8);
          return 8;
        }
      }
      if (nonblocking) throw vfs::VfsError{kEAGAIN, "timerfd"};
      WSAPOLLFD p{reader_, POLLRDNORM, 0};
      WSAPoll(&p, 1, -1);
    }
  }
  size_t write(uint64_t, std::span<const uint8_t>) override { throw vfs::VfsError{kEINVAL, "timerfd"}; }
  void truncate(uint64_t) override { throw vfs::VfsError{kEINVAL, "ftruncate"}; }
  bool seekable() const override { return false; }
  intptr_t host_socket() const override { return intptr_t(reader_); }

  // Nanoseconds on the timer's clock.
  int64_t now() const { return clock_ == kClockRealtime ? clock::unix_millis() * 1000000 : clock::monotonic_nanos(); }

  void get(Itimerspec* out) {
    std::lock_guard<std::mutex> guard(lock_);
    int64_t left = next_ ? std::max<int64_t>(1, next_ - now()) : 0;
    *out = Itimerspec{interval_ / 1000000000, interval_ % 1000000000, left / 1000000000, left % 1000000000};
  }

  void set(int flags, const Itimerspec& v, Itimerspec* old) {
    std::lock_guard<std::mutex> settime(set_lock_);
    SetThreadpoolTimer(timer_, nullptr, 0, 0);  // the callback, if running, finishes first
    WaitForThreadpoolTimerCallbacks(timer_, TRUE);
    std::lock_guard<std::mutex> guard(lock_);
    if (old) {
      int64_t left = next_ ? std::max<int64_t>(1, next_ - now()) : 0;
      *old = Itimerspec{interval_ / 1000000000, interval_ % 1000000000, left / 1000000000, left % 1000000000};
    }
    if (ticks_ > 0) {
      ticks_ = 0;
      take_byte();
    }
    int64_t value = v.value_sec * 1000000000 + v.value_nsec;
    interval_ = v.interval_sec * 1000000000 + v.interval_nsec;
    if (value == 0) {
      next_ = 0;
      return;
    }
    next_ = (flags & kTfdTimerAbstime) ? value : now() + value;
    arm();
  }

 private:
  // Called with lock_ held: the pool timer for next_ (relative, in 100 ns units).
  void arm() {
    int64_t delay = std::max<int64_t>(0, next_ - now());
    ULARGE_INTEGER due;
    due.QuadPart = uint64_t(-(delay / 100));
    FILETIME ft{due.LowPart, due.HighPart};
    SetThreadpoolTimer(timer_, &ft, 0, 0);
  }

  static void CALLBACK expired(PTP_CALLBACK_INSTANCE, void* self, PTP_TIMER) {
    auto* t = static_cast<TimerFd*>(self);
    std::lock_guard<std::mutex> guard(t->lock_);
    if (t->next_ == 0) return;
    int64_t now = t->now();
    if (now < t->next_) {  // early (the pool's resolution): wait for the rest
      t->arm();
      return;
    }
    uint64_t count = 1;
    if (t->interval_ > 0) {
      count += uint64_t((now - t->next_) / t->interval_);
      t->next_ += int64_t(count) * t->interval_;
    } else {
      t->next_ = 0;
    }
    bool was_zero = t->ticks_ == 0;
    t->ticks_ += count;
    if (was_zero) {
      char one = 1;
      ::send(t->writer_, &one, 1, 0);
    }
    if (t->next_) t->arm();
  }

  void take_byte() {
    char byte;
    while (::recv(reader_, &byte, 1, 0) != 1) {
      WSAPOLLFD p{reader_, POLLRDNORM, 0};
      WSAPoll(&p, 1, -1);
    }
  }

  std::mutex set_lock_, lock_;
  uint64_t ticks_ = 0;
  int64_t next_ = 0, interval_ = 0;  // nanoseconds on the clock; next_ 0: disarmed
  SOCKET reader_, writer_;
  const int clock_;
  PTP_TIMER timer_ = nullptr;
};

int AA_SYSV bi_timerfd_create(int clock, int flags) {
  if (flags & ~(kEfdCloexec | kONonblock)) return fail(kEINVAL);
  if (clock == kClockRealtimeAlarm || clock == kClockBoottimeAlarm) return fail(kEPERM);
  if (clock != kClockRealtime && clock != kClockMonotonic && clock != kClockBoottime) return fail(kEINVAL);
  SOCKET s[2];
  if (!loopback_pair(lx::kSockStream, s)) return wsa_fail();
  auto t = std::make_shared<TimerFd>(s[0], s[1], clock == kClockRealtime ? kClockRealtime : kClockMonotonic);
  if (!t->ok()) return fail(kENOMEM);
  t->nonblocking = (flags & kONonblock) != 0;
  return on_vfs(-1, [&](vfs::Vfs& v) { return v.install(t, vfs::kO_RDWR | (flags & (kONonblock | kEfdCloexec)), "anon_inode:[timerfd]"); });
}

TimerFd* timer_of(int fd, std::shared_ptr<vfs::OpenFile>& file) {
  file = open_file(fd);
  if (!file) return nullptr;
  auto* t = dynamic_cast<TimerFd*>(file.get());
  if (!t) set_errno(kEINVAL);
  return t;
}

int AA_SYSV bi_timerfd_settime(int fd, int flags, const Itimerspec* value, Itimerspec* old) {
  if (!value) return fail(kEFAULT);
  if (flags & ~(kTfdTimerAbstime | kTfdTimerCancelOnSet)) return fail(kEINVAL);
  if (value->value_nsec < 0 || value->value_nsec >= 1000000000 || value->interval_nsec < 0 ||
      value->interval_nsec >= 1000000000 || value->value_sec < 0 || value->interval_sec < 0) {
    return fail(kEINVAL);
  }
  std::shared_ptr<vfs::OpenFile> file;
  TimerFd* t = timer_of(fd, file);
  if (!t) return -1;
  t->set(flags, *value, old);
  return 0;
}
int AA_SYSV bi_timerfd_gettime(int fd, Itimerspec* out) {
  if (!out) return fail(kEFAULT);
  std::shared_ptr<vfs::OpenFile> file;
  TimerFd* t = timer_of(fd, file);
  if (!t) return -1;
  t->get(out);
  return 0;
}

// --- signalfd (sys/signalfd.h) ---------------------------------------------------------------------
// The signals of its mask pending for the reader or its process, which it blocks, read in place of
// their handlers. As the counters above, a byte in a loopback pair while one of them is pending.
class SignalFd final : public CounterFile, public SignalWatcher {
 public:
  SignalFd(SOCKET reader, SOCKET writer, uint64_t mask) : reader_(reader), writer_(writer), mask_(mask) {}
  ~SignalFd() override {
    closesocket(reader_);
    closesocket(writer_);
  }
  vfs::VStat stat() override {
    vfs::VStat st;
    st.type = vfs::NodeType::kFile;
    st.mode = 0100600;
    return st;
  }
  // As many signalfd_siginfo (128 bytes) as `out` holds: the first waited for, the others taken.
  size_t read(uint64_t, std::span<uint8_t> out) override {
    if (out.size() < kInfoSize) throw vfs::VfsError{kEINVAL, "signalfd"};
    size_t done = 0;
    while (done + kInfoSize <= out.size()) {
      LinuxSiginfo info;
      if (take_signal(mask_, &info)) {
        fill(out.data() + done, info);
        done += kInfoSize;
      } else if (done) {
        break;
      } else if (nonblocking) {
        throw vfs::VfsError{kEAGAIN, "signalfd"};
      } else if (wait_with_mask(nullptr, -1, [this](int milliseconds) { return wait(milliseconds); }) < 0) {
        throw vfs::VfsError{kEINTR, "signalfd"};
      }
    }
    return done;
  }
  size_t write(uint64_t, std::span<const uint8_t>) override { throw vfs::VfsError{kEINVAL, "signalfd"}; }
  void truncate(uint64_t) override { throw vfs::VfsError{kEINVAL, "ftruncate"}; }
  bool seekable() const override { return false; }
  intptr_t host_socket() const override { return intptr_t(reader_); }

  void set_mask(uint64_t mask) {
    mask_ = mask;
    pending_signals_changed();
  }
  void pending_signals_changed() override {
    SignalsDeferred deferred;
    std::lock_guard<std::mutex> guard(lock_);
    const bool now = signal_pending(mask_);
    if (now == shown_) return;
    shown_ = now;
    char byte = 1;
    if (now) {
      ::send(writer_, &byte, 1, 0);
      return;
    }
    while (::recv(reader_, &byte, 1, 0) != 1) {
      WSAPOLLFD p{reader_, POLLRDNORM, 0};
      WSAPoll(&p, 1, -1);
    }
  }

 private:
  static constexpr size_t kInfoSize = 128;
  struct LinuxSiginfo {  // siginfo_t (signals.cpp)
    int32_t signo, error, code, pad, first;
    uint32_t second;
    uint64_t value;
    uint8_t rest[96];
  };
  static_assert(sizeof(LinuxSiginfo) == 128);
  // signalfd_copyinfo: a timer's id and overrun, or a process and its user.
  static void fill(uint8_t* out, const LinuxSiginfo& i) {
    std::memset(out, 0, kInfoSize);
    const auto put = [&](size_t at, const auto& v) { std::memcpy(out + at, &v, sizeof v); };
    put(0, i.signo), put(4, i.error), put(8, i.code);
    const bool timer = i.code == -2, value = timer || i.code == -1;  // SI_TIMER, SI_QUEUE
    put(timer ? 24 : 12, i.first);
    put(timer ? 32 : 16, i.second);
    if (value) put(44, int32_t(i.value)), put(48, i.value);
    if (i.signo == 17) put(40, int32_t(i.value));  // SIGCHLD: the status
  }
  // Whether a signal may be there, within some milliseconds; one that is another thread's keeps the
  // descriptor readable, hence the pause.
  int wait(int milliseconds) {
    WSAPOLLFD p{reader_, POLLRDNORM, 0};
    if (WSAPoll(&p, 1, milliseconds) <= 0) return 0;
    Sleep(1);
    return 1;
  }

  std::mutex lock_;
  bool shown_ = false;
  SOCKET reader_, writer_;
  std::atomic<uint64_t> mask_;
};

int AA_SYSV bi_signalfd(int fd, const uint64_t* mask, int flags) {
  if (flags & ~(kEfdCloexec | kONonblock)) return fail(kEINVAL);
  if (!mask) return fail(kEFAULT);
  const uint64_t wanted = *mask & ~(uint64_t(1) << 8 | uint64_t(1) << 18);  // SIGKILL, SIGSTOP: never
  if (fd != -1) {
    const std::shared_ptr<vfs::OpenFile> file = open_file(fd);
    if (!file) return -1;
    auto* s = dynamic_cast<SignalFd*>(file.get());
    if (!s) return fail(kEINVAL);
    s->set_mask(wanted);
    return fd;
  }
  SOCKET s[2];
  if (!loopback_pair(lx::kSockStream, s)) return wsa_fail();
  auto file = std::make_shared<SignalFd>(s[0], s[1], wanted);
  file->nonblocking = (flags & kONonblock) != 0;
  watch_signals(file);
  file->pending_signals_changed();
  return on_vfs(-1, [&](vfs::Vfs& v) { return v.install(file, vfs::kO_RDWR | (flags & (kONonblock | kEfdCloexec)), "anon_inode:[signalfd]"); });
}

// --- pidfd (sys/pidfd.h) -----------------------------------------------------------------------------
// This process, or a child of it (children.cpp): readable for poll once it has ended.
class PidFd final : public CounterFile {
 public:
  PidFd(SOCKET reader, SOCKET writer, int pid) : reader_(reader), writer_(writer), pid_(pid) {}
  ~PidFd() override {
    closesocket(reader_);
    closesocket(writer_);
  }
  vfs::VStat stat() override {
    vfs::VStat st;
    st.type = vfs::NodeType::kFile;
    st.mode = 0100600;
    return st;
  }
  size_t read(uint64_t, std::span<uint8_t>) override { throw vfs::VfsError{kEINVAL, "pidfd"}; }
  size_t write(uint64_t, std::span<const uint8_t>) override { throw vfs::VfsError{kEINVAL, "pidfd"}; }
  void truncate(uint64_t) override { throw vfs::VfsError{kEINVAL, "ftruncate"}; }
  bool seekable() const override { return false; }
  intptr_t host_socket() const override { return intptr_t(reader_); }
  int pid() const { return pid_; }
  void ended() {
    const char byte = 1;
    ::send(writer_, &byte, 1, 0);
  }

 private:
  SOCKET reader_, writer_;
  const int pid_;
};
int AA_SYSV bi_pidfd_open(int pid, unsigned flags) {
  if ((flags & ~unsigned(kONonblock)) || pid <= 0) return fail(kEINVAL);
  SOCKET s[2];
  if (!loopback_pair(lx::kSockStream, s)) return wsa_fail();
  auto file = std::make_shared<PidFd>(s[0], s[1], pid);
  if (pid != int(GetCurrentProcessId())) {
    const std::weak_ptr<PidFd> weak = file;
    if (!when_child_ends(pid, [weak] { if (const auto f = weak.lock()) f->ended(); })) {
      return fail(cpu_clock_nanos(int(~uint32_t(pid) << 3 | 6)) >= 0 ? kEINVAL : kESRCH);  // a thread; nobody
    }
  }
  return on_vfs(-1, [&](vfs::Vfs& v) { return v.install(file, vfs::kO_RDWR | vfs::kO_CLOEXEC | int(flags), "anon_inode:[pidfd]"); });
}
int AA_SYSV bi_pidfd_getfd(int pidfd, int target, unsigned flags) {
  if (flags) return fail(kEINVAL);
  const int pid = process_of_pidfd(pidfd);
  if (pid < 0) return fail(kEBADF);
  if (pid != int(GetCurrentProcessId())) return fail(kEPERM);
  return on_vfs(-1, [&](vfs::Vfs& v) { return v.dup_from(target, 3, true); });
}
int AA_SYSV bi_pidfd_send_signal(int pidfd, int sig, const int32_t* info, unsigned flags) {
  if (flags) return fail(kEINVAL);
  const int pid = process_of_pidfd(pidfd);
  if (pid < 0) return fail(kEBADF);
  if (info) {
    if (info[0] != sig) return fail(kEINVAL);
    const bool ours = pid == int(GetCurrentProcessId());
    if (!ours && (info[2] >= 0 || info[2] == -6)) return fail(kEPERM);  // as the kernel's own, or tgkill's
    uint64_t value;
    std::memcpy(&value, info + 6, sizeof value);
    if (ours) return reinterpret_cast<int(AA_SYSV*)(int, int, uint64_t)>(lookup("sigqueue"))(pid, sig, value);
  }
  return reinterpret_cast<int(AA_SYSV*)(int, int)>(lookup("kill"))(pid, sig);
}

// __cmsg_nxthdr (CMSG_NXTHDR): the control message after `cmsg` in msg's buffer, or nullptr.
// bionic's LP64 struct msghdr has msg_control at 32 and msg_controllen at 40; a cmsghdr starts
// with its size_t cmsg_len, and messages are aligned on 8 bytes.
void* AA_SYSV bi_cmsg_nxthdr(void* msg, void* cmsg) {
  auto* m = static_cast<uint8_t*>(msg);
  uint8_t* control;
  uint64_t controllen, len;
  std::memcpy(&control, m + 32, 8);
  std::memcpy(&controllen, m + 40, 8);
  std::memcpy(&len, cmsg, 8);
  uint8_t* next = static_cast<uint8_t*>(cmsg) + ((len + 7) & ~uint64_t(7));
  if (uint64_t(next + 16 - control) > controllen) return nullptr;
  return next;
}

// --- epoll (sys/epoll.h) --------------------------------------------------------------------------
// An interest list of descriptors that poll can wait on (sockets, pipes, eventfds); epoll_wait polls
// them in slices of at most 100 ms (wait_with_mask), so that a change another thread makes to the
// list is seen in that time. EPOLLONESHOT disables an entry once reported, until EPOLL_CTL_MOD. An entry whose
// descriptor was closed (or reused for another file) leaves the list, as closing the last
// reference does on Linux. Not done: EPOLLET is level-triggered here, EPOLLEXCLUSIVE and
// EPOLLWAKEUP are ignored, and an epoll descriptor cannot be watched (EPERM) nor polled.

constexpr uint32_t kEpollOneshot = 1u << 30;
constexpr int kEpollCtlAdd = 1, kEpollCtlDel = 2, kEpollCtlMod = 3;

#pragma pack(push, 4)
struct EpollEvent {  // packed on x86_64, as the kernel's
  uint32_t events;
  uint64_t data;
};
#pragma pack(pop)
static_assert(sizeof(EpollEvent) == 12);

class Epoll final : public vfs::OpenFile {
 public:
  struct Entry {
    uint32_t events = 0;
    uint64_t data = 0;
    std::weak_ptr<vfs::OpenFile> file;
    bool disabled = false;
  };
  vfs::VStat stat() override {
    vfs::VStat st;
    st.type = vfs::NodeType::kFile;
    st.mode = 0100600;
    return st;
  }
  size_t read(uint64_t, std::span<uint8_t>) override { throw vfs::VfsError{kEINVAL, "epoll"}; }
  size_t write(uint64_t, std::span<const uint8_t>) override { throw vfs::VfsError{kEINVAL, "epoll"}; }
  void truncate(uint64_t) override { throw vfs::VfsError{kEINVAL, "ftruncate"}; }
  bool seekable() const override { return false; }

  std::mutex lock;
  std::map<int, Entry> interest;
};

int create_epoll(int flags) {
  auto e = std::make_shared<Epoll>();
  return on_vfs(-1, [&](vfs::Vfs& v) { return v.install(e, vfs::kO_RDWR | flags, "anon_inode:[eventpoll]"); });
}
int AA_SYSV bi_epoll_create(int size) { return size <= 0 ? fail(kEINVAL) : create_epoll(0); }
int AA_SYSV bi_epoll_create1(int flags) { return (flags & ~kEfdCloexec) ? fail(kEINVAL) : create_epoll(flags); }

int AA_SYSV bi_epoll_ctl(int epfd, int op, int fd, const EpollEvent* event) {
  auto file = open_file(epfd);
  if (!file) return -1;
  auto* ep = dynamic_cast<Epoll*>(file.get());
  if (!ep) return fail(kEINVAL);
  auto target = open_file(fd);
  if (!target) return -1;
  if (fd == epfd) return fail(kEINVAL);
  if (target->host_socket() < 0) return fail(kEPERM);  // regular files, directories, epoll
  std::lock_guard<std::mutex> guard(ep->lock);
  auto it = ep->interest.find(fd);
  if (it != ep->interest.end() && it->second.file.lock() != target) {  // a closed descriptor reused
    ep->interest.erase(it);
    it = ep->interest.end();
  }
  switch (op) {
    case kEpollCtlAdd:
      if (it != ep->interest.end()) return fail(kEEXIST);
      if (!event) return fail(kEFAULT);
      ep->interest[fd] = Epoll::Entry{event->events, event->data, target, false};
      return 0;
    case kEpollCtlMod:
      if (it == ep->interest.end()) return fail(kENOENT);
      if (!event) return fail(kEFAULT);
      it->second.events = event->events;
      it->second.data = event->data;
      it->second.disabled = false;
      return 0;
    case kEpollCtlDel:
      if (it == ep->interest.end()) return fail(kENOENT);
      ep->interest.erase(it);
      return 0;
    default: return fail(kEINVAL);
  }
}

// One look at the list, for up to `milliseconds`: how many are ready, 0 for none yet.
int look_at(Epoll& ep, EpollEvent* events, int maxevents, int milliseconds) {
  std::vector<Pollfd> fds;
  std::vector<std::pair<int, std::shared_ptr<vfs::OpenFile>>> watched;
  {
    std::lock_guard<std::mutex> guard(ep.lock);
    for (auto it = ep.interest.begin(); it != ep.interest.end();) {
      auto f = it->second.file.lock();
      int saved = error_number();
      auto current = on_vfs<std::shared_ptr<vfs::OpenFile>>(nullptr, [&](vfs::Vfs& v) { return v.open_file(it->first); });
      error_number() = saved;
      if (!f || current != f) {
        it = ep.interest.erase(it);
        continue;
      }
      if (!it->second.disabled) {
        // EPOLLIN, EPOLLPRI, EPOLLOUT and the *NORM, *BAND bits are poll's (EPOLLRDHUP too).
        fds.push_back(Pollfd{it->first, int16_t(it->second.events & 0x23ff), 0});
        watched.emplace_back(it->first, f);
      }
      ++it;
    }
  }
  if (fds.empty()) {
    if (milliseconds) Sleep(DWORD(milliseconds));
    return 0;
  }
  const int ready = bi_poll(fds.data(), fds.size(), milliseconds);
  if (ready < 0) return -1;
  int count = 0;
  std::lock_guard<std::mutex> guard(ep.lock);
  for (size_t i = 0; i < fds.size() && count < maxevents; ++i) {
    if (!fds[i].revents || (fds[i].revents & lx::kPollNval)) continue;
    auto it = ep.interest.find(fds[i].fd);
    if (it == ep.interest.end() || it->second.disabled || it->second.file.lock() != watched[i].second) continue;
    events[count].events = uint32_t(uint16_t(fds[i].revents));
    events[count].data = it->second.data;
    if (it->second.events & kEpollOneshot) it->second.disabled = true;
    ++count;
  }
  return count;
}
int wait_events(int epfd, EpollEvent* events, int maxevents, int64_t timeout, const uint64_t* mask) {
  if (maxevents <= 0) return fail(kEINVAL);
  if (!events) return fail(kEFAULT);
  auto file = open_file(epfd);
  if (!file) return -1;
  auto* ep = dynamic_cast<Epoll*>(file.get());
  if (!ep) return fail(kEINVAL);
  return wait_with_mask(mask, timeout, [&](int milliseconds) { return look_at(*ep, events, maxevents, milliseconds); });
}
int AA_SYSV bi_epoll_pwait(int epfd, EpollEvent* events, int maxevents, int timeout, const uint64_t* mask) {
  return wait_events(epfd, events, maxevents, timeout < 0 ? -1 : int64_t(timeout) * 1000000, mask);
}
int AA_SYSV bi_epoll_wait(int epfd, EpollEvent* events, int maxevents, int timeout) {
  return bi_epoll_pwait(epfd, events, maxevents, timeout, nullptr);
}
int AA_SYSV bi_epoll_pwait2(int epfd, EpollEvent* events, int maxevents, const int64_t* timeout, const uint64_t* mask) {
  int64_t wait;
  if (!wait_time(timeout, &wait)) return fail(kEINVAL);
  return wait_events(epfd, events, maxevents, wait, mask);
}

}  // namespace

// A connected pair of loopback stream sockets (Windows SOCKETs), for a wake-up channel.
bool loopback_socket_pair(uintptr_t out[2]) {
  SOCKET s[2];
  if (!loopback_pair(lx::kSockStream, s)) return false;
  out[0] = uintptr_t(s[0]);
  out[1] = uintptr_t(s[1]);
  return true;
}

// fcntl(F_SETFL) of a socket: O_NONBLOCK reaches Winsock (files.cpp).
void socket_status_flags(int fd, int flags) {
  Held h;
  int saved = error_number();
  if (!hold(fd, h)) {
    error_number() = saved;
    return;
  }
  if (auto* c = dynamic_cast<Counter*>(h.file.get())) {
    c->nonblocking = (flags & kONonblock) != 0;
    return;
  }
  u_long on = (flags & kONonblock) ? 1 : 0;
  if (h.file->host_socket_nonblocking(on != 0)) return;  // one that Java made
  ioctlsocket(h.s, FIONBIO, &on);
  if (h.ours) h.ours->nonblocking = on != 0;
}

// read and write of a socket descriptor, without the process's lock: -2 when `fd` is no socket.
int process_of_pidfd(int fd) {
  const int saved = error_number();
  const std::shared_ptr<vfs::OpenFile> file = fd > 2 ? open_file(fd) : nullptr;
  set_errno(saved);
  const auto* p = dynamic_cast<const PidFd*>(file.get());
  return p ? p->pid() : -1;
}

int64_t socket_read(int fd, void* buf, size_t n) {
  Held h;
  int saved = error_number();
  if (fd <= 2 || !hold(fd, h)) {
    error_number() = saved;
    return -2;
  }
  if (dynamic_cast<Counter*>(h.file.get())) {
    try {
      return int64_t(h.file->read(0, {static_cast<uint8_t*>(buf), n}));
    } catch (const vfs::VfsError& err) {
      return fail(err.err);
    }
  }
  if (is_unix_fd(fd)) return bi_recv(fd, buf, n, 0);  // records and datagrams whole
  const int r = transfer(h, 0, false, [&] { return ::recv(h.s, static_cast<char*>(buf), int(n), 0); });
  return r == SOCKET_ERROR ? transfer_fail(h, WSAGetLastError(), false) : r;
}
int64_t socket_write(int fd, const void* buf, size_t n) {
  Held h;
  int saved = error_number();
  if (fd <= 2 || !hold(fd, h)) {
    error_number() = saved;
    return -2;
  }
  if (dynamic_cast<Counter*>(h.file.get())) {
    try {
      return int64_t(h.file->write(0, {static_cast<const uint8_t*>(buf), n}));
    } catch (const vfs::VfsError& err) {
      return fail(err.err);
    }
  }
  if (is_unix_fd(fd)) return bi_send(fd, buf, n, 0);
  return send_bytes(h, buf, n, 0, 0);
}

// readv and writev of a socket: one message, -2 when `fd` is no socket (or a counter).
int64_t socket_vector(int fd, const void* iov, int count, bool write) {
  Held h;
  int saved = error_number();
  bool socket = fd > 2 && hold(fd, h) && !dynamic_cast<Counter*>(h.file.get());
  if (!socket) {
    error_number() = saved;
    return -2;
  }
  Msghdr m{};
  m.iov = static_cast<Iovec*>(const_cast<void*>(iov));  // struct iovec, which neither call changes
  m.iovlen = size_t(count);
  return write ? bi_sendmsg(fd, &m, 0) : bi_recvmsg(fd, &m, 0);
}

int loopback_descriptor(uintptr_t& peer) {
  SOCKET s[2];
  if (!loopback_pair(lx::kSockStream, s)) return wsa_fail();
  const int fd = install(std::make_shared<Socket>(s[0], lx::kAfUnix, lx::kSockStream, 0), vfs::kO_CLOEXEC);
  if (fd < 0) closesocket(s[1]);
  else peer = s[1];
  return fd;
}

void add_net(Table& t) {
  t["getifaddrs"] = addr(&bi_getifaddrs);
  t["freeifaddrs"] = addr(&bi_freeifaddrs);
  t["if_nametoindex"] = addr(&bi_if_nametoindex);
  t["if_indextoname"] = addr(&bi_if_indextoname);
  t["pidfd_open"] = addr(&bi_pidfd_open);
  t["pidfd_getfd"] = addr(&bi_pidfd_getfd);
  t["pidfd_send_signal"] = addr(&bi_pidfd_send_signal);
  t["signalfd"] = addr(&bi_signalfd);
  t["signalfd64"] = addr(&bi_signalfd);
  t["eventfd"] = addr(&bi_eventfd);
  t["inotify_init"] = addr(&bi_inotify_init);
  t["inotify_init1"] = addr(&bi_inotify_init1);
  t["inotify_add_watch"] = addr(&bi_inotify_add_watch);
  t["inotify_rm_watch"] = addr(&bi_inotify_rm_watch);
  t["eventfd_read"] = addr(&bi_eventfd_read);
  t["eventfd_write"] = addr(&bi_eventfd_write);
  t["timerfd_create"] = addr(&bi_timerfd_create);
  t["timerfd_settime"] = addr(&bi_timerfd_settime);
  t["timerfd_gettime"] = addr(&bi_timerfd_gettime);
  t["__cmsg_nxthdr"] = addr(&bi_cmsg_nxthdr);
  t["epoll_create"] = addr(&bi_epoll_create);
  t["epoll_create1"] = addr(&bi_epoll_create1);
  t["epoll_ctl"] = addr(&bi_epoll_ctl);
  t["epoll_wait"] = addr(&bi_epoll_wait);
  t["epoll_pwait"] = t["epoll_pwait64"] = addr(&bi_epoll_pwait);
  t["epoll_pwait2"] = t["epoll_pwait2_64"] = addr(&bi_epoll_pwait2);
  t["socket"] = addr(&bi_socket);
  t["bind"] = addr(&bi_bind);
  t["connect"] = addr(&bi_connect);
  t["listen"] = addr(&bi_listen);
  t["accept"] = addr(&bi_accept);
  t["accept4"] = addr(&bi_accept4);
  t["send"] = addr(&bi_send);
  t["sendto"] = addr(&bi_sendto);
  t["__sendto_chk"] = addr(&bi_sendto_chk);
  t["sendmsg"] = addr(&bi_sendmsg);
  t["sendmmsg"] = addr(&bi_sendmmsg);
  t["recvmmsg"] = addr(&bi_recvmmsg);
  t["recv"] = addr(&bi_recv);
  t["recvfrom"] = addr(&bi_recvfrom);
  t["__recvfrom_chk"] = addr(&bi_recvfrom_chk);
  t["recvmsg"] = addr(&bi_recvmsg);
  t["shutdown"] = addr(&bi_shutdown);
  t["getsockname"] = addr(&bi_getsockname);
  t["getpeername"] = addr(&bi_getpeername);
  t["setsockopt"] = addr(&bi_setsockopt);
  t["getsockopt"] = addr(&bi_getsockopt);
  t["socketpair"] = addr(&bi_socketpair);
  t["pipe"] = addr(&bi_pipe);
  t["pipe2"] = addr(&bi_pipe2);
  t["poll"] = addr(&bi_poll);
  t["__poll_chk"] = addr(&bi_poll_chk);
  t["ppoll"] = t["ppoll64"] = addr(&bi_ppoll);
  t["__ppoll_chk"] = addr(&bi_ppoll_chk);
  t["__ppoll64_chk"] = addr(&bi_ppoll64_chk);
  t["pselect"] = t["pselect64"] = addr(&bi_pselect);
  t["select"] = addr(&bi_select);
  t["__FD_SET_chk"] = addr(&bi_fd_set_chk);
  t["__FD_CLR_chk"] = addr(&bi_fd_clr_chk);
  t["__FD_ISSET_chk"] = addr(&bi_fd_isset_chk);
  t["getaddrinfo"] = addr(&bi_getaddrinfo);
  t["freeaddrinfo"] = addr(&bi_freeaddrinfo);
  t["gai_strerror"] = addr(&bi_gai_strerror);
  t["getnameinfo"] = addr(&bi_getnameinfo);
  t["inet_ntop"] = addr(&bi_inet_ntop);
  t["inet_pton"] = addr(&bi_inet_pton);
  t["inet_addr"] = addr(&bi_inet_addr);
  t["inet_aton"] = addr(&bi_inet_aton);
  t["inet_ntoa"] = addr(&bi_inet_ntoa);
  t["htonl"] = addr(&bi_htonl);
  t["ntohl"] = addr(&bi_htonl);
  t["htons"] = addr(&bi_htons);
  t["ntohs"] = addr(&bi_htons);
  t["gethostname"] = addr(&bi_gethostname);
}

}  // namespace aa::bionic
