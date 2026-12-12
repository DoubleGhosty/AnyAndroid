// sys/socket.h, poll.h, netdb.h and arpa/inet.h of the .so on Winsock (G4). A socket is a
// descriptor of the process's VFS, as the libcore's are: these shims make AF_INET and AF_INET6
// sockets of their own, and send to, receive from and poll the libcore's too (through
// vfs::OpenFile::host_socket). Calls that wait (connect, accept, recv, poll...) run without the
// process's lock. bionic's structures are converted where Winsock's differ (AF_INET6 is 10,
// SOL_SOCKET 1, the SO_* options, struct linger, timeouts as struct timeval, addrinfo's layout).
// Without the INTERNET permission socket() fails with EACCES and getaddrinfo with EAI_NODATA,
// as Android's netd refuses them. Names are looked up in the image's /system/etc/hosts first,
// then by Windows' resolver, as the libcore does.
// pipe, pipe2 and socketpair make a pair of loopback sockets (Windows has no pipe that WSAPoll
// waits on), as the libcore's pipes and OpenJDK's Windows PipeImpl.
// Not here yet: AF_UNIX and AF_NETLINK sockets (EAFNOSUPPORT), ancillary data (SCM_RIGHTS), the
// libcore's traffic accounting of these sockets; SOCK_SEQPACKET pairs keep no record boundaries.
#include <winsock2.h>
#include <ws2tcpip.h>

#include <atomic>
#include <cstring>
#include <memory>
#include <sstream>
#include <string>
#include <vector>

#include "bionic/internal.h"
#include "common/linux_net.h"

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

int install(std::shared_ptr<Socket> sock, int flags) {
  if (flags & kONonblock) {
    u_long on = 1;
    ioctlsocket(SOCKET(sock->host_socket()), FIONBIO, &on);
    sock->nonblocking = true;
  }
  return on_vfs(-1, [&](vfs::Vfs& v) { return v.install(sock, vfs::kO_RDWR | (flags & kONonblock), "socket:"); });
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
void to_linux(const sockaddr* sa, int sa_len, void* addr, uint32_t* len) {
  if (!addr || !len) return;
  sockaddr_storage tmp{};
  std::memcpy(&tmp, sa, size_t(std::min<int>(sa_len, sizeof tmp)));
  uint16_t family = uint16_t(::aa::linuxnet::linux_family(tmp.ss_family));
  std::memcpy(&tmp, &family, 2);
  std::memcpy(addr, &tmp, std::min<size_t>(*len, size_t(sa_len)));
  *len = uint32_t(sa_len);
}

// --- Sockets -------------------------------------------------------------------------------------

int AA_SYSV bi_socket(int domain, int type, int protocol) {
  int flags = type & (kONonblock | 02000000);
  type &= ~(kONonblock | 02000000);
  if (domain != lx::kAfInet && domain != lx::kAfInet6) return fail(lx::kEAFNOSUPPORT);
  if (!process().internet) return fail(kEACCES);
  if (type != lx::kSockStream && type != lx::kSockDgram && type != lx::kSockRaw) return fail(lx::kEPROTONOSUPPORT);
  ensure_winsock();
  SOCKET s = ::socket(::aa::linuxnet::win_family(domain), type, protocol);
  if (s == INVALID_SOCKET) return wsa_fail();
  return install(std::make_shared<Socket>(s, domain, type, protocol), flags);
}

int AA_SYSV bi_bind(int fd, const void* addr, uint32_t len) {
  Held h;
  if (!hold(fd, h)) return -1;
  sockaddr_storage ss;
  int n;
  if (!to_win(addr, len, ss, n)) return fail(lx::kEAFNOSUPPORT);
  return ::bind(h.s, reinterpret_cast<sockaddr*>(&ss), n) == SOCKET_ERROR ? wsa_fail() : 0;
}

int AA_SYSV bi_connect(int fd, const void* addr, uint32_t len) {
  Held h;
  if (!hold(fd, h)) return -1;
  sockaddr_storage ss;
  int n;
  if (!to_win(addr, len, ss, n)) return fail(lx::kEAFNOSUPPORT);
  if (::connect(h.s, reinterpret_cast<sockaddr*>(&ss), n) == SOCKET_ERROR) {
    int e = WSAGetLastError();
    return fail(e == WSAEWOULDBLOCK ? lx::kEINPROGRESS : linux_errno(e));
  }
  return 0;
}

int AA_SYSV bi_listen(int fd, int backlog) {
  Held h;
  if (!hold(fd, h)) return -1;
  return ::listen(h.s, backlog) == SOCKET_ERROR ? wsa_fail() : 0;
}

int AA_SYSV bi_accept4(int fd, void* addr, uint32_t* len, int flags) {
  Held h;
  if (!hold(fd, h)) return -1;
  sockaddr_storage ss{};
  int n = sizeof ss;
  SOCKET c = ::accept(h.s, reinterpret_cast<sockaddr*>(&ss), &n);
  if (c == INVALID_SOCKET) return wsa_fail();
  // A socket accepted from a non-blocking one is non-blocking on Windows, not on Linux.
  u_long off = 0;
  ioctlsocket(c, FIONBIO, &off);
  to_linux(reinterpret_cast<sockaddr*>(&ss), n, addr, len);
  int family = h.ours ? h.ours->family_ : ::aa::linuxnet::linux_family(ss.ss_family);
  return install(std::make_shared<Socket>(c, family, lx::kSockStream, 0), flags);
}
int AA_SYSV bi_accept(int fd, void* addr, uint32_t* len) { return bi_accept4(fd, addr, len, 0); }

// MSG_DONTWAIT on a blocking socket: non-blocking for this call.
struct DontWait {
  SOCKET s;
  bool active = false;
  DontWait(SOCKET sock, int flags, const Held& h) : s(sock) {
    if ((flags & lx::kMsgDontwait) && !(h.ours && h.ours->nonblocking)) {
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
  Held h;
  if (!hold(fd, h)) return -1;
  DontWait dw(h.s, flags, h);
  sockaddr_storage ss;
  int sl = 0;
  if (addr && !to_win(addr, len, ss, sl)) return fail(lx::kEAFNOSUPPORT);
  int r = addr ? ::sendto(h.s, static_cast<const char*>(buf), int(n), win_flags(flags), reinterpret_cast<sockaddr*>(&ss), sl)
               : ::send(h.s, static_cast<const char*>(buf), int(n), win_flags(flags));
  return r == SOCKET_ERROR ? wsa_fail(true) : r;
}
int64_t AA_SYSV bi_send(int fd, const void* buf, size_t n, int flags) { return bi_sendto(fd, buf, n, flags, nullptr, 0); }

int64_t AA_SYSV bi_recvfrom(int fd, void* buf, size_t n, int flags, void* addr, uint32_t* len) {
  Held h;
  if (!hold(fd, h)) return -1;
  DontWait dw(h.s, flags, h);
  sockaddr_storage ss{};
  int sl = sizeof ss;
  int r = ::recvfrom(h.s, static_cast<char*>(buf), int(n), win_flags(flags), addr ? reinterpret_cast<sockaddr*>(&ss) : nullptr,
                     addr ? &sl : nullptr);
  if (r == SOCKET_ERROR) {
    int e = WSAGetLastError();
    if (e == WSAEMSGSIZE) return int64_t(n);  // a datagram cut to the buffer, as Linux returns it
    return fail(linux_errno(e));
  }
  if (addr) to_linux(reinterpret_cast<sockaddr*>(&ss), sl, addr, len);
  return r;
}
int64_t AA_SYSV bi_recv(int fd, void* buf, size_t n, int flags) { return bi_recvfrom(fd, buf, n, flags, nullptr, nullptr); }

// bionic's struct msghdr and iovec on LP64. No ancillary data is sent or received.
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
int64_t AA_SYSV bi_sendmsg(int fd, const Msghdr* m, int flags) {
  Held h;
  if (!hold(fd, h)) return -1;
  DontWait dw(h.s, flags, h);
  auto b = buffers(m);
  sockaddr_storage ss;
  int sl = 0;
  if (m->name && !to_win(m->name, m->namelen, ss, sl)) return fail(lx::kEAFNOSUPPORT);
  DWORD sent = 0;
  if (WSASendTo(h.s, b.data(), DWORD(b.size()), &sent, DWORD(win_flags(flags)), m->name ? reinterpret_cast<sockaddr*>(&ss) : nullptr,
                sl, nullptr, nullptr) == SOCKET_ERROR) {
    return wsa_fail(true);
  }
  return int64_t(sent);
}
int64_t AA_SYSV bi_recvmsg(int fd, Msghdr* m, int flags) {
  Held h;
  if (!hold(fd, h)) return -1;
  DontWait dw(h.s, flags, h);
  auto b = buffers(m);
  sockaddr_storage ss{};
  int sl = sizeof ss;
  DWORD got = 0, wflags = DWORD(win_flags(flags));
  m->flags = 0;
  if (WSARecvFrom(h.s, b.data(), DWORD(b.size()), &got, &wflags, m->name ? reinterpret_cast<sockaddr*>(&ss) : nullptr,
                  m->name ? &sl : nullptr, nullptr, nullptr) == SOCKET_ERROR) {
    int e = WSAGetLastError();
    if (e != WSAEMSGSIZE) return fail(linux_errno(e));
    m->flags |= kMsgTrunc;
    for (const auto& w : b) got += w.len;
  }
  if (m->name) to_linux(reinterpret_cast<sockaddr*>(&ss), sl, m->name, &m->namelen);
  m->controllen = 0;
  return int64_t(got);
}

int AA_SYSV bi_shutdown(int fd, int how) {
  Held h;
  if (!hold(fd, h)) return -1;
  if (how < 0 || how > 2) return fail(kEINVAL);
  return ::shutdown(h.s, how) == SOCKET_ERROR ? wsa_fail() : 0;
}

int name_of(int fd, void* addr, uint32_t* len, bool peer) {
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
int AA_SYSV bi_setsockopt(int fd, int level, int option, const void* value, uint32_t len) {
  Held h;
  if (!hold(fd, h)) return -1;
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
  if (level == lx::kSolSocket) {
    switch (option) {
      case lx::kSoType: {
        int t = 0, n = sizeof t;
        if (h.ours) return put_int(h.ours->type_);
        getsockopt(h.s, SOL_SOCKET, SO_TYPE, reinterpret_cast<char*>(&t), &n);
        return put_int(t);
      }
      case lx::kSoDomain: return put_int(h.ours ? h.ours->family_ : lx::kAfInet);
      case lx::kSoProtocol:
        return put_int(h.ours && h.ours->protocol_ ? h.ours->protocol_ : (h.ours && h.ours->type_ == lx::kSockDgram ? IPPROTO_UDP : IPPROTO_TCP));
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
int AA_SYSV bi_poll(Pollfd* fds, uint64_t nfds, int timeout) {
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
  if (w.empty()) {
    if (!ready && timeout != 0) Sleep(timeout < 0 ? INFINITE : DWORD(timeout));
    return ready;
  }
  int rc = WSAPoll(w.data(), ULONG(w.size()), ready ? 0 : timeout);
  if (rc == SOCKET_ERROR) return wsa_fail();
  for (size_t k = 0; k < w.size(); ++k) {
    Pollfd& p = fds[which[k]];
    p.revents = ::aa::linuxnet::from_wsa_events(w[k].revents, p.events);
    if (p.revents) ++ready;
  }
  return ready;
}

// select on Linux's fd_set (1024 bits), through poll.
int AA_SYSV bi_select(int nfds, uint64_t* readfds, uint64_t* writefds, uint64_t* exceptfds, int64_t* timeout) {
  std::vector<Pollfd> p;
  auto in = [](uint64_t* set, int fd) { return set && (set[fd / 64] >> (fd % 64)) & 1; };
  for (int fd = 0; fd < nfds && fd < 1024; ++fd) {
    int16_t ev = int16_t((in(readfds, fd) ? lx::kPollIn : 0) | (in(writefds, fd) ? lx::kPollOut : 0));
    if (ev || in(exceptfds, fd)) p.push_back(Pollfd{fd, ev, 0});
  }
  int ms = timeout ? int(timeout[0] * 1000 + timeout[1] / 1000) : -1;
  int r = bi_poll(p.data(), p.size(), ms);
  if (r < 0) return r;
  for (uint64_t* set : {readfds, writefds, exceptfds}) {
    if (set) std::memset(set, 0, 128);
  }
  int count = 0;
  for (const Pollfd& e : p) {
    if (e.revents & lx::kPollNval) return fail(kEBADF);
    if (readfds && (e.revents & (lx::kPollIn | lx::kPollHup | lx::kPollErr))) readfds[e.fd / 64] |= 1ull << (e.fd % 64), ++count;
    if (writefds && (e.revents & (lx::kPollOut | lx::kPollErr))) writefds[e.fd / 64] |= 1ull << (e.fd % 64), ++count;
  }
  if (timeout) timeout[0] = timeout[1] = 0;
  return count;
}
// FORTIFY's fd_set helpers (bionic's __FD_SET_chk...): the bit, after checking fd < 1024.
void check_fd(int fd, size_t set_size) {
  if (fd < 0 || fd >= 1024) fortify_fatal("FD_SET: file descriptor " + std::to_string(fd) + " >= FD_SETSIZE 1024");
  if (set_size < 128) fortify_fatal("FD_SET: set is too small: " + std::to_string(set_size) + " < 128");
}
void AA_SYSV bi_fd_set_chk(int fd, uint64_t* set, size_t size) {
  check_fd(fd, size);
  set[fd / 64] |= 1ull << (fd % 64);
}
void AA_SYSV bi_fd_clr_chk(int fd, uint64_t* set, size_t size) {
  check_fd(fd, size);
  set[fd / 64] &= ~(1ull << (fd % 64));
}
int AA_SYSV bi_fd_isset_chk(int fd, const uint64_t* set, size_t size) {
  check_fd(fd, size);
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
  std::vector<uint8_t> bytes;
  if (!process().vfs) return found;
  bool ok = on_vfs(false, [&](vfs::Vfs& v) {
    bytes = v.read_file("/system/etc/hosts", 1u << 20);
    return true;
  });
  if (!ok) return found;
  std::istringstream lines(std::string(bytes.begin(), bytes.end()));
  std::string line;
  auto lower = [](std::string s) {
    for (char& c : s) c = char(std::tolower(uint8_t(c)));
    return s;
  };
  std::string wanted = lower(node);
  while (std::getline(lines, line)) {
    if (size_t hash = line.find('#'); hash != std::string::npos) line.resize(hash);
    std::istringstream words(line);
    std::string address, name;
    if (!(words >> address)) continue;
    bool match = false;
    while (words >> name) match = match || lower(name) == wanted;
    if (!match) continue;
    sockaddr_storage ss{};
    if ((win_family == AF_UNSPEC || win_family == AF_INET) &&
        inet_pton(AF_INET, address.c_str(), &reinterpret_cast<sockaddr_in*>(&ss)->sin_addr) == 1) {
      ss.ss_family = AF_INET;
      found.push_back(ss);
    } else if ((win_family == AF_UNSPEC || win_family == AF_INET6) &&
               inet_pton(AF_INET6, address.c_str(), &reinterpret_cast<sockaddr_in6*>(&ss)->sin6_addr) == 1) {
      ss.ss_family = AF_INET6;
      found.push_back(ss);
    }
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
uint32_t AA_SYSV bi_inet_addr(const char* s) {
  in_addr a;
  return ::inet_pton(AF_INET, s, &a) == 1 ? a.s_addr : 0xffffffffu;
}
int AA_SYSV bi_inet_aton(const char* s, in_addr* out) { return ::inet_pton(AF_INET, s, out) == 1; }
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

}  // namespace

// fcntl(F_SETFL) of a socket: O_NONBLOCK reaches Winsock (files.cpp).
void socket_status_flags(int fd, int flags) {
  Held h;
  int saved = error_number();
  if (!hold(fd, h)) {
    error_number() = saved;
    return;
  }
  u_long on = (flags & kONonblock) ? 1 : 0;
  ioctlsocket(h.s, FIONBIO, &on);
  if (h.ours) h.ours->nonblocking = on != 0;
}

// read and write of a socket descriptor, without the process's lock: -2 when `fd` is no socket.
int64_t socket_read(int fd, void* buf, size_t n) {
  Held h;
  int saved = error_number();
  if (fd <= 2 || !hold(fd, h)) {
    error_number() = saved;
    return -2;
  }
  int r = ::recv(h.s, static_cast<char*>(buf), int(n), 0);
  return r == SOCKET_ERROR ? wsa_fail() : r;
}
int64_t socket_write(int fd, const void* buf, size_t n) {
  Held h;
  int saved = error_number();
  if (fd <= 2 || !hold(fd, h)) {
    error_number() = saved;
    return -2;
  }
  int r = ::send(h.s, static_cast<const char*>(buf), int(n), 0);
  return r == SOCKET_ERROR ? wsa_fail(true) : r;
}

void add_net(Table& t) {
  t["socket"] = addr(&bi_socket);
  t["bind"] = addr(&bi_bind);
  t["connect"] = addr(&bi_connect);
  t["listen"] = addr(&bi_listen);
  t["accept"] = addr(&bi_accept);
  t["accept4"] = addr(&bi_accept4);
  t["send"] = addr(&bi_send);
  t["sendto"] = addr(&bi_sendto);
  t["sendmsg"] = addr(&bi_sendmsg);
  t["recv"] = addr(&bi_recv);
  t["recvfrom"] = addr(&bi_recvfrom);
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
  t["__poll_chk"] = addr(&bi_poll);  // its extra size argument is ignored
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
