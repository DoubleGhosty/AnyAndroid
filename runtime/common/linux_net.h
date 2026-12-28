#pragma once

// Linux (bionic x86_64) networking values and their Winsock counterparts, shared by the libcore's
// natives (framework-bridge/libcore_net.cpp) and the bionic shims (runtime/bionic/net.cpp):
// constants, errno and EAI_* of Winsock errors, gai_strerror's texts, address families, socket
// options and poll events.

#include <winsock2.h>
#include <ws2tcpip.h>

#include <cstdint>
#include <optional>

namespace aa::linuxnet {

// Linux (bionic x86_64) values, as the Java side sees them.
namespace lx {
constexpr int32_t kAfUnspec = 0, kAfUnix = 1, kAfInet = 2, kAfInet6 = 10;
constexpr int32_t kSockStream = 1, kSockDgram = 2, kSockRaw = 3, kSockSeqpacket = 5, kSockNonblock = 04000,
                  kSockCloexec = 02000000;
constexpr int32_t kSolSocket = 1, kIpprotoIp = 0, kIpprotoTcp = 6, kIpprotoIpv6 = 41;
constexpr int32_t kSoReuseaddr = 2, kSoType = 3, kSoError = 4, kSoDontroute = 5, kSoBroadcast = 6, kSoSndbuf = 7,
                  kSoRcvbuf = 8, kSoKeepalive = 9, kSoOobinline = 10, kSoLinger = 13, kSoReuseport = 15,
                  kSoPasscred = 16, kSoRcvlowat = 18, kSoSndlowat = 19, kSoRcvtimeo = 20, kSoSndtimeo = 21, kSoAcceptconn = 30,
                  kSoProtocol = 38, kSoDomain = 39;
constexpr int32_t kTcpNodelay = 1, kTcpMaxseg = 2, kTcpKeepidle = 4, kTcpKeepintvl = 5, kTcpKeepcnt = 6;
// TCP_USER_TIMEOUT: how long (ms) sent data may stay unacknowledged before the connection is
// dropped (GmsCore's GCM connection sets it); Windows 10 has the same as TCP_MAXRTMS.
constexpr int32_t kTcpUserTimeout = 18;
constexpr int32_t kIpTos = 1, kIpTtl = 2, kIpMulticastTtl = 33, kIpMulticastLoop = 34, kIpMulticastAll = 49;
// Path MTU discovery and the received TOS/traffic class (QUIC sockets): IP_MTU_DISCOVER, IP_RECVTOS,
// IP_MTU; IPV6_MTU_DISCOVER, IPV6_MTU, IPV6_RECVTCLASS. IP_PMTUDISC_DONT 0, WANT 1, DO 2, PROBE 3,
// INTERFACE 4, OMIT 5.
constexpr int32_t kIpMtuDiscover = 10, kIpRecvtos = 13, kIpMtu = 14, kIpv6MtuDiscover = 23, kIpv6Mtu = 24,
                  kIpv6Recvtclass = 66;
constexpr int32_t kIpv6UnicastHops = 16, kIpv6MulticastHops = 18, kIpv6MulticastLoop = 19, kIpv6V6only = 26,
                  kIpv6Tclass = 67;
constexpr int16_t kPollIn = 0x1, kPollOut = 0x4, kPollErr = 0x8, kPollHup = 0x10, kPollNval = 0x20,
                  kPollRdnorm = 0x40, kPollWrnorm = 0x100;
constexpr int32_t kMsgOob = 1, kMsgPeek = 2, kMsgDontroute = 4, kMsgDontwait = 0x40;
enum : int32_t {
  kEPERM = 1, kENOENT = 2, kEINTR = 4, kEIO = 5, kENXIO = 6, kEBADF = 9, kEAGAIN = 11, kENOMEM = 12, kEACCES = 13, kEFAULT = 14,
  kEINVAL = 22, kEMFILE = 24, kEPIPE = 32, kEDOM = 33, kENOTSOCK = 88, kEDESTADDRREQ = 89, kEMSGSIZE = 90,
  kEPROTOTYPE = 91, kENOPROTOOPT = 92, kEPROTONOSUPPORT = 93, kESOCKTNOSUPPORT = 94, kEOPNOTSUPP = 95,
  kEPFNOSUPPORT = 96, kEAFNOSUPPORT = 97, kEADDRINUSE = 98, kEADDRNOTAVAIL = 99, kENETDOWN = 100,
  kENETUNREACH = 101, kENETRESET = 102, kECONNABORTED = 103, kECONNRESET = 104, kENOBUFS = 105, kEISCONN = 106,
  kENOTCONN = 107, kETOOMANYREFS = 109, kETIMEDOUT = 110, kECONNREFUSED = 111, kEHOSTDOWN = 112,
  kEHOSTUNREACH = 113, kEALREADY = 114, kEINPROGRESS = 115,
};
// netdb.h
constexpr int32_t kEaiAgain = 2, kEaiBadflags = 3, kEaiFail = 4, kEaiFamily = 5, kEaiMemory = 6, kEaiNodata = 7,
                  kEaiNoname = 8, kEaiService = 9, kEaiSocktype = 10, kEaiOverflow = 14, kEaiMax = 15;
}  // namespace lx

// The Linux errno of a Winsock error. `sending`: a send, which Linux fails
// with EPIPE once the connection is shut down for writing.
inline int32_t linux_errno(int wsa, bool sending = false) {
  switch (wsa) {
    case WSAEINTR: return lx::kEINTR;
    case WSAEBADF: return lx::kEBADF;
    case WSAEACCES: return lx::kEACCES;
    case WSAEFAULT: return lx::kEFAULT;
    case WSAEINVAL: return lx::kEINVAL;
    case WSAEMFILE: return lx::kEMFILE;
    case WSAEWOULDBLOCK: return lx::kEAGAIN;
    case WSAEINPROGRESS: return lx::kEINPROGRESS;
    case WSAEALREADY: return lx::kEALREADY;
    case WSAENOTSOCK: return lx::kENOTSOCK;
    case WSAEDESTADDRREQ: return lx::kEDESTADDRREQ;
    case WSAEMSGSIZE: return lx::kEMSGSIZE;
    case WSAEPROTOTYPE: return lx::kEPROTOTYPE;
    case WSAENOPROTOOPT: return lx::kENOPROTOOPT;
    case WSAEPROTONOSUPPORT: return lx::kEPROTONOSUPPORT;
    case WSAESOCKTNOSUPPORT: return lx::kESOCKTNOSUPPORT;
    case WSAEOPNOTSUPP: return lx::kEOPNOTSUPP;
    case WSAEPFNOSUPPORT: return lx::kEPFNOSUPPORT;
    case WSAEAFNOSUPPORT: return lx::kEAFNOSUPPORT;
    case WSAEADDRINUSE: return lx::kEADDRINUSE;
    case WSAEADDRNOTAVAIL: return lx::kEADDRNOTAVAIL;
    case WSAENETDOWN: return lx::kENETDOWN;
    case WSAENETUNREACH: return lx::kENETUNREACH;
    case WSAENETRESET: return lx::kENETRESET;
    case WSAECONNABORTED: return lx::kECONNABORTED;
    case WSAECONNRESET: return lx::kECONNRESET;
    case WSAENOBUFS: return lx::kENOBUFS;
    case WSAEISCONN: return lx::kEISCONN;
    case WSAENOTCONN: return lx::kENOTCONN;
    case WSAESHUTDOWN: return sending ? lx::kEPIPE : lx::kENOTCONN;
    case WSAETOOMANYREFS: return lx::kETOOMANYREFS;
    case WSAETIMEDOUT: return lx::kETIMEDOUT;
    case WSAECONNREFUSED: return lx::kECONNREFUSED;
    case WSAEHOSTDOWN: return lx::kEHOSTDOWN;
    case WSAEHOSTUNREACH: return lx::kEHOSTUNREACH;
    case WSA_NOT_ENOUGH_MEMORY: return lx::kENOMEM;
    default: return lx::kEIO;
  }
}

// bionic's EAI_* value of a getaddrinfo/getnameinfo failure of Windows.
inline int32_t linux_eai(int rc) {
  switch (rc) {
    case WSATRY_AGAIN: return lx::kEaiAgain;
    case WSAEINVAL: return lx::kEaiBadflags;
    case WSANO_RECOVERY: return lx::kEaiFail;
    case WSAEAFNOSUPPORT: return lx::kEaiFamily;
    case WSA_NOT_ENOUGH_MEMORY: return lx::kEaiMemory;
    case WSANO_DATA: return lx::kEaiNodata;
    case WSAHOST_NOT_FOUND: return lx::kEaiNoname;
    case WSATYPE_NOT_FOUND: return lx::kEaiService;
    case WSAESOCKTNOSUPPORT: return lx::kEaiSocktype;
    case WSAEFAULT: return lx::kEaiOverflow;
    default: return lx::kEaiFail;
  }
}

// bionic's gai_strerror (libc/dns/net/getaddrinfo.c).
inline const char* gai_text(int32_t error) {
  static const char* const kTexts[] = {
      "Success",
      "Address family for hostname not supported",
      "Temporary failure in name resolution",
      "Invalid value for ai_flags",
      "Non-recoverable failure in name resolution",
      "ai_family not supported",
      "Memory allocation failure",
      "No address associated with hostname",
      "hostname nor servname provided, or not known",
      "servname not supported for ai_socktype",
      "ai_socktype not supported",
      "System error returned in errno",
      "Invalid value for hints",
      "Resolved protocol is unknown",
      "Argument buffer overflow",
      "Unknown error",
  };
  if (error < 0 || error > lx::kEaiMax) error = lx::kEaiMax;
  return kTexts[error];
}

inline int win_family(int32_t linux_family) {
  return linux_family == lx::kAfInet ? AF_INET : linux_family == lx::kAfInet6 ? AF_INET6 : linux_family == 0 ? AF_UNSPEC : -1;
}

inline int32_t linux_family(int win) { return win == AF_INET ? lx::kAfInet : win == AF_INET6 ? lx::kAfInet6 : win; }

inline void ensure_winsock() {
  static const bool started = [] {
    WSADATA data;
    return WSAStartup(MAKEWORD(2, 2), &data) == 0;
  }();
  (void)started;
}

// ipv6_available() of net_util_md.c: whether an IPv6 socket can be made.
inline bool ipv6_available() {
  static const bool available = [] {
    ensure_winsock();
    SOCKET s = socket(AF_INET6, SOCK_STREAM, 0);
    if (s == INVALID_SOCKET) return false;
    closesocket(s);
    return true;
  }();
  return available;
}

// --- bind --------------------------------------------------------------------------------

// Windows lets a datagram socket take, for every address, a port that another program holds on one of them, and that one
// then gets the datagrams sent there. Linux refuses it (EADDRINUSE) unless both share the port (SO_REUSEADDR). Windows
// says so to an exclusive socket only, which cannot be shared later: another one asks first. Not as on Linux: two
// sockets on the very same address must both be shared before they are bound; a shared one is not refused.
// bind(2) of a socket: 0 or the Winsock error.
inline int bind_socket(SOCKET s, const sockaddr* address, int length) {
  WSAPROTOCOL_INFOW about{};
  BOOL shared = FALSE, alone = TRUE;
  int size = sizeof about, flag = sizeof shared;
  const bool asks = reinterpret_cast<const sockaddr_in*>(address)->sin_port != 0 &&
                    getsockopt(s, SOL_SOCKET, SO_PROTOCOL_INFOW, reinterpret_cast<char*>(&about), &size) == 0 &&
                    about.iSocketType == SOCK_DGRAM &&
                    getsockopt(s, SOL_SOCKET, SO_REUSEADDR, reinterpret_cast<char*>(&shared), &flag) == 0 && !shared;
  if (asks) {
    const SOCKET first = ::socket(address->sa_family, SOCK_DGRAM, 0);
    if (first != INVALID_SOCKET) {
      DWORD only_v6 = 0;
      int n = sizeof only_v6;
      if (address->sa_family == AF_INET6 && getsockopt(s, IPPROTO_IPV6, IPV6_V6ONLY, reinterpret_cast<char*>(&only_v6), &n) == 0) {
        setsockopt(first, IPPROTO_IPV6, IPV6_V6ONLY, reinterpret_cast<const char*>(&only_v6), sizeof only_v6);
      }
      setsockopt(first, SOL_SOCKET, SO_EXCLUSIVEADDRUSE, reinterpret_cast<const char*>(&alone), sizeof alone);
      const bool taken = ::bind(first, address, length) == SOCKET_ERROR && WSAGetLastError() == WSAEADDRINUSE;
      closesocket(first);
      if (taken) return WSAEADDRINUSE;
    }
  }
  return ::bind(s, address, length) == SOCKET_ERROR ? WSAGetLastError() : 0;
}

// --- Socket options ----------------------------------------------------------------------

struct WinOption {
  int level;
  int name;
};

// The Winsock option of a Linux level and option, if Winsock has it.
inline std::optional<WinOption> win_option(int32_t level, int32_t option) {
  switch (level) {
    case lx::kSolSocket:
      switch (option) {
        case lx::kSoReuseaddr: return WinOption{SOL_SOCKET, SO_REUSEADDR};
        case lx::kSoType: return WinOption{SOL_SOCKET, SO_TYPE};
        case lx::kSoError: return WinOption{SOL_SOCKET, SO_ERROR};
        case lx::kSoDontroute: return WinOption{SOL_SOCKET, SO_DONTROUTE};
        case lx::kSoBroadcast: return WinOption{SOL_SOCKET, SO_BROADCAST};
        case lx::kSoSndbuf: return WinOption{SOL_SOCKET, SO_SNDBUF};
        case lx::kSoRcvbuf: return WinOption{SOL_SOCKET, SO_RCVBUF};
        case lx::kSoKeepalive: return WinOption{SOL_SOCKET, SO_KEEPALIVE};
        case lx::kSoOobinline: return WinOption{SOL_SOCKET, SO_OOBINLINE};
        case lx::kSoLinger: return WinOption{SOL_SOCKET, SO_LINGER};
        case lx::kSoRcvlowat: return WinOption{SOL_SOCKET, SO_RCVLOWAT};
        case lx::kSoSndlowat: return WinOption{SOL_SOCKET, SO_SNDLOWAT};
        case lx::kSoAcceptconn: return WinOption{SOL_SOCKET, SO_ACCEPTCONN};
        default: return std::nullopt;
      }
    case lx::kIpprotoTcp:
      switch (option) {
        case lx::kTcpNodelay: return WinOption{IPPROTO_TCP, TCP_NODELAY};
        case lx::kTcpMaxseg: return WinOption{IPPROTO_TCP, TCP_MAXSEG};
        case lx::kTcpKeepidle: return WinOption{IPPROTO_TCP, TCP_KEEPIDLE};
        case lx::kTcpKeepintvl: return WinOption{IPPROTO_TCP, TCP_KEEPINTVL};
        case lx::kTcpKeepcnt: return WinOption{IPPROTO_TCP, TCP_KEEPCNT};
        case lx::kTcpUserTimeout: return WinOption{IPPROTO_TCP, TCP_MAXRTMS};
        default: return std::nullopt;
      }
    case lx::kIpprotoIp:
      switch (option) {
        case lx::kIpTos: return WinOption{IPPROTO_IP, IP_TOS};
        case lx::kIpTtl: return WinOption{IPPROTO_IP, IP_TTL};
        case lx::kIpMulticastTtl: return WinOption{IPPROTO_IP, IP_MULTICAST_TTL};
        case lx::kIpMulticastLoop: return WinOption{IPPROTO_IP, IP_MULTICAST_LOOP};
        case lx::kIpRecvtos: return WinOption{IPPROTO_IP, IP_RECVTOS};
        case lx::kIpMtu: return WinOption{IPPROTO_IP, IP_MTU};
        default: return std::nullopt;
      }
    case lx::kIpprotoIpv6:
      switch (option) {
        case lx::kIpv6UnicastHops: return WinOption{IPPROTO_IPV6, IPV6_UNICAST_HOPS};
        case lx::kIpv6MulticastHops: return WinOption{IPPROTO_IPV6, IPV6_MULTICAST_HOPS};
        case lx::kIpv6MulticastLoop: return WinOption{IPPROTO_IPV6, IPV6_MULTICAST_LOOP};
        case lx::kIpv6V6only: return WinOption{IPPROTO_IPV6, IPV6_V6ONLY};
        case lx::kIpv6Tclass: return WinOption{IPPROTO_IPV6, IPV6_TCLASS};
        case lx::kIpv6Recvtclass: return WinOption{IPPROTO_IPV6, IPV6_RECVTCLASS};
        case lx::kIpv6Mtu: return WinOption{IPPROTO_IPV6, IPV6_MTU};
        default: return std::nullopt;
      }
    default: return std::nullopt;
  }
}

inline int16_t to_wsa_events(int16_t events) {
  return int16_t((events & (lx::kPollIn | lx::kPollRdnorm) ? POLLRDNORM : 0) |
                 (events & (lx::kPollOut | lx::kPollWrnorm) ? POLLWRNORM : 0));
}

inline int16_t from_wsa_events(int16_t wsa, int16_t wanted) {
  int16_t r = 0;
  if (wsa & (POLLRDNORM | POLLRDBAND)) r |= int16_t(wanted & (lx::kPollIn | lx::kPollRdnorm));
  if (wsa & POLLWRNORM) r |= int16_t(wanted & (lx::kPollOut | lx::kPollWrnorm));
  if (wsa & POLLERR) r |= lx::kPollErr;
  if (wsa & POLLHUP) r |= lx::kPollHup;
  if (wsa & POLLNVAL) r |= lx::kPollNval;
  return r;
}


}  // namespace aa::linuxnet
