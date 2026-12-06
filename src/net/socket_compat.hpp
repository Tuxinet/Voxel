#pragma once

// Thin portability layer over BSD sockets (Linux/macOS) and Winsock (Windows).

#ifdef _WIN32
#ifndef NOMINMAX
#define NOMINMAX
#endif
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <winsock2.h>
#include <ws2tcpip.h>
#else
#include <arpa/inet.h>
#include <cerrno>
#include <fcntl.h>
#include <netdb.h>
#include <netinet/in.h>
#include <sys/socket.h>
#include <unistd.h>
#endif

#include <cstddef>

namespace lve::net {

#ifdef _WIN32
using socket_t = SOCKET;
inline const socket_t INVALID_SOCK = INVALID_SOCKET;
using ssize_type = int;
using sockbuf_t = char;
#else
using socket_t = int;
inline constexpr socket_t INVALID_SOCK = -1;
using ssize_type = ssize_t;
using sockbuf_t = void;
#endif

// Winsock must be initialised once per process before any socket call; no-op elsewhere.
inline bool ensureSocketsInitialized() {
#ifdef _WIN32
  static const bool ok = [] {
    WSADATA data{};
    return ::WSAStartup(MAKEWORD(2, 2), &data) == 0;
  }();
  return ok;
#else
  return true;
#endif
}

inline void closeSocket(socket_t s) {
#ifdef _WIN32
  ::closesocket(s);
#else
  ::close(s);
#endif
}

inline void setNonBlocking(socket_t s) {
#ifdef _WIN32
  u_long mode = 1;
  ::ioctlsocket(s, FIONBIO, &mode);
  // Windows reports ICMP "port unreachable" from an earlier sendto as WSAECONNRESET on the next
  // recvfrom of a UDP socket; turn that off so a vanished peer doesn't interrupt polling.
  BOOL reportReset = FALSE;
  DWORD bytes = 0;
  ::WSAIoctl(s, _WSAIOW(IOC_VENDOR, 12) /* SIO_UDP_CONNRESET */, &reportReset, sizeof(reportReset), nullptr, 0,
             &bytes, nullptr, nullptr);
#else
  const int flags = ::fcntl(s, F_GETFL, 0);
  if (flags >= 0)
    ::fcntl(s, F_SETFL, flags | O_NONBLOCK);
#endif
}

// Receive timeout for blocking sockets, in milliseconds.
inline void setRecvTimeoutMs(socket_t s, unsigned ms) {
#ifdef _WIN32
  const DWORD timeout = ms;
  ::setsockopt(s, SOL_SOCKET, SO_RCVTIMEO, reinterpret_cast<const char *>(&timeout), sizeof(timeout));
#else
  timeval tv{};
  tv.tv_sec = static_cast<time_t>(ms / 1000);
  tv.tv_usec = static_cast<suseconds_t>((ms % 1000) * 1000);
  ::setsockopt(s, SOL_SOCKET, SO_RCVTIMEO, &tv, sizeof(tv));
#endif
}

inline void setIntOption(socket_t s, int level, int name, int value) {
  ::setsockopt(s, level, name, reinterpret_cast<const char *>(&value), sizeof(value));
}

inline ssize_type sendTo(socket_t s, const void *data, size_t len, const sockaddr *to, socklen_t toLen) {
  return ::sendto(s, static_cast<const sockbuf_t *>(data), static_cast<int>(len), 0, to, toLen);
}

inline ssize_type recvFrom(socket_t s, void *buf, size_t len, sockaddr *from, socklen_t *fromLen) {
  return ::recvfrom(s, static_cast<sockbuf_t *>(buf), static_cast<int>(len), 0, from, fromLen);
}

} // namespace lve::net
