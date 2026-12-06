#include "nat_mapper.hpp"

#include "socket_compat.hpp"

#ifdef _WIN32
#include <iphlpapi.h>
#else
#include <ifaddrs.h>
#include <net/if.h>
#endif

#if LVE_HAS_MINIUPNPC
#include <miniupnpc/miniupnpc.h>
#include <miniupnpc/upnpcommands.h>
#endif

// std
#include <chrono>
#include <cstring>
#include <fstream>
#include <sstream>
#include <vector>

namespace lve {

namespace {

#ifdef _WIN32
// Walks the operational, non-loopback adapters (with their gateways) and calls fn(adapter) on each.
template <typename Fn> void forEachUpAdapter(Fn &&fn) {
  ULONG size = 16 * 1024;
  std::vector<unsigned char> buffer;
  ULONG result = ERROR_BUFFER_OVERFLOW;
  for (int attempt = 0; attempt < 3 && result == ERROR_BUFFER_OVERFLOW; attempt++) {
    buffer.resize(size);
    result = ::GetAdaptersAddresses(AF_UNSPEC,
                                    GAA_FLAG_INCLUDE_GATEWAYS | GAA_FLAG_SKIP_ANYCAST | GAA_FLAG_SKIP_MULTICAST |
                                        GAA_FLAG_SKIP_DNS_SERVER,
                                    nullptr, reinterpret_cast<IP_ADAPTER_ADDRESSES *>(buffer.data()), &size);
  }
  if (result != NO_ERROR)
    return;
  for (auto *a = reinterpret_cast<IP_ADAPTER_ADDRESSES *>(buffer.data()); a != nullptr; a = a->Next) {
    if (a->OperStatus != IfOperStatusUp || a->IfType == IF_TYPE_SOFTWARE_LOOPBACK)
      continue;
    fn(*a);
  }
}
#endif

// Finds the default IPv4 gateway address (dotted string).
std::string findDefaultGatewayIpv4() {
#ifdef _WIN32
  std::string gateway;
  forEachUpAdapter([&](const IP_ADAPTER_ADDRESSES &a) {
    for (auto *g = a.FirstGatewayAddress; g != nullptr && gateway.empty(); g = g->Next) {
      if (g->Address.lpSockaddr && g->Address.lpSockaddr->sa_family == AF_INET) {
        char buf[INET_ADDRSTRLEN]{};
        const auto *sa = reinterpret_cast<const sockaddr_in *>(g->Address.lpSockaddr);
        if (sa->sin_addr.s_addr != 0 && ::inet_ntop(AF_INET, &sa->sin_addr, buf, sizeof(buf)))
          gateway = buf;
      }
    }
  });
  return gateway;
#else
  // Parses Linux /proc/net/route.
  std::ifstream f("/proc/net/route");
  if (!f)
    return {};
  std::string line;
  std::getline(f, line); // header
  while (std::getline(f, line)) {
    std::istringstream iss(line);
    std::string iface;
    unsigned long dest = 0, gw = 0;
    if (!(iss >> iface >> std::hex >> dest >> gw))
      continue;
    if (dest == 0 && gw != 0) {
      in_addr addr{};
      addr.s_addr = static_cast<uint32_t>(gw);
      char buf[INET_ADDRSTRLEN]{};
      if (::inet_ntop(AF_INET, &addr, buf, sizeof(buf)))
        return buf;
    }
  }
  return {};
#endif
}

// Keeps the first usable LAN IPv4 (not link-local) and the first global unicast IPv6 (2000::/3).
void considerAddress(const sockaddr *addr, std::string &outIpv4, std::string &outIpv6) {
  if (addr->sa_family == AF_INET && outIpv4.empty()) {
    char buf[INET_ADDRSTRLEN]{};
    const auto *sa = reinterpret_cast<const sockaddr_in *>(addr);
    if (::inet_ntop(AF_INET, &sa->sin_addr, buf, sizeof(buf))) {
      const std::string ip(buf);
      if (ip.rfind("169.254.", 0) != 0)
        outIpv4 = ip;
    }
  } else if (addr->sa_family == AF_INET6 && outIpv6.empty()) {
    const auto *sa = reinterpret_cast<const sockaddr_in6 *>(addr);
    if ((sa->sin6_addr.s6_addr[0] & 0xE0) == 0x20) {
      char buf[INET6_ADDRSTRLEN]{};
      if (::inet_ntop(AF_INET6, &sa->sin6_addr, buf, sizeof(buf)))
        outIpv6 = buf;
    }
  }
}

} // namespace

NatMapper::~NatMapper() { stop(); }

NatStatus NatMapper::status() const {
  std::lock_guard<std::mutex> lock(mutex);
  return current;
}

void NatMapper::startAsync(uint16_t udpPort) {
  stop();
  stopRequested = false;
  {
    std::lock_guard<std::mutex> lock(mutex);
    current = NatStatus{};
    current.state = NatStatus::State::Mapping;
    current.mappedPort = udpPort;
    current.message = "Discovering router (UPnP / NAT-PMP)...";
  }
  worker = std::thread(&NatMapper::workerMain, this, udpPort);
}

void NatMapper::stop() {
  stopRequested = true;
  if (worker.joinable())
    worker.join();
  if (mappedViaUpnp)
    unmapUpnp();
  if (mappedViaNatPmp)
    unmapNatPmp();
  mappedViaUpnp = false;
  mappedViaNatPmp = false;
  activePort = 0;
}

void NatMapper::discoverLocalAddresses(std::string &outIpv4, std::string &outIpv6) {
#ifdef _WIN32
  forEachUpAdapter([&](const IP_ADAPTER_ADDRESSES &a) {
    for (auto *u = a.FirstUnicastAddress; u != nullptr; u = u->Next) {
      if (u->Address.lpSockaddr)
        considerAddress(u->Address.lpSockaddr, outIpv4, outIpv6);
    }
  });
#else
  ifaddrs *ifaddr = nullptr;
  if (::getifaddrs(&ifaddr) != 0 || !ifaddr)
    return;
  for (ifaddrs *ifa = ifaddr; ifa != nullptr; ifa = ifa->ifa_next) {
    if (!ifa->ifa_addr || (ifa->ifa_flags & IFF_LOOPBACK) || !(ifa->ifa_flags & IFF_UP))
      continue;
    considerAddress(ifa->ifa_addr, outIpv4, outIpv6);
  }
  ::freeifaddrs(ifaddr);
#endif
}

bool NatMapper::isCgnatOrPrivate(const std::string &ipv4) {
  in_addr addr{};
  if (::inet_pton(AF_INET, ipv4.c_str(), &addr) != 1)
    return false;
  const uint32_t ip = ntohl(addr.s_addr);
  const uint8_t a = static_cast<uint8_t>((ip >> 24) & 0xFFu);
  const uint8_t b = static_cast<uint8_t>((ip >> 16) & 0xFFu);
  if (a == 100 && b >= 64 && b <= 127)
    return true; // 100.64.0.0/10 CGNAT
  if (a == 10)
    return true;
  if (a == 172 && b >= 16 && b <= 31)
    return true;
  if (a == 192 && b == 168)
    return true;
  return false;
}

bool NatMapper::tryUpnpMap(uint16_t udpPort, std::string &extIp, std::string &err) {
#if LVE_HAS_MINIUPNPC
  int error = 0;
  UPNPDev *devlist = ::upnpDiscover(2000, nullptr, nullptr, UPNP_LOCAL_PORT_ANY, 0, 2, &error);
  if (!devlist) {
    err = "No UPnP router found";
    return false;
  }

  UPNPUrls urls{};
  IGDdatas data{};
  char lanAddr[64]{};
#if defined(MINIUPNPC_API_VERSION) && MINIUPNPC_API_VERSION >= 18
  char wanAddr[64]{};
  const int valid = ::UPNP_GetValidIGD(devlist, &urls, &data, lanAddr, sizeof(lanAddr), wanAddr, sizeof(wanAddr));
#else
  const int valid = ::UPNP_GetValidIGD(devlist, &urls, &data, lanAddr, sizeof(lanAddr));
#endif
  ::freeUPNPDevlist(devlist);
  if (valid != 1 && valid != 2) {
    ::FreeUPNPUrls(&urls);
    err = "No connected UPnP IGD found";
    return false;
  }

  const std::string portStr = std::to_string(udpPort);
  int r = ::UPNP_AddPortMapping(urls.controlURL, data.first.servicetype, portStr.c_str(), portStr.c_str(), lanAddr,
                                "Voxel Multiplayer Server", "UDP", nullptr, "3600");
  if (r != UPNPCOMMAND_SUCCESS) {
    // Some routers reject finite leases; retry with permanent lease "0".
    r = ::UPNP_AddPortMapping(urls.controlURL, data.first.servicetype, portStr.c_str(), portStr.c_str(), lanAddr,
                              "Voxel Multiplayer Server", "UDP", nullptr, "0");
  }
  if (r != UPNPCOMMAND_SUCCESS) {
    ::FreeUPNPUrls(&urls);
    err = "UPnP port mapping rejected (code " + std::to_string(r) + ")";
    return false;
  }

  char extBuf[64]{};
  if (::UPNP_GetExternalIPAddress(urls.controlURL, data.first.servicetype, extBuf) == UPNPCOMMAND_SUCCESS)
    extIp = extBuf;

  upnpControlUrl = urls.controlURL ? urls.controlURL : "";
  upnpServiceType = data.first.servicetype;
  activePort = udpPort;
  mappedViaUpnp = true;
  ::FreeUPNPUrls(&urls);
  return true;
#else
  (void)udpPort;
  (void)extIp;
  err = "Built without miniupnpc";
  return false;
#endif
}

void NatMapper::unmapUpnp() {
#if LVE_HAS_MINIUPNPC
  if (!mappedViaUpnp || upnpControlUrl.empty() || activePort == 0)
    return;
  const std::string portStr = std::to_string(activePort);
  ::UPNP_DeletePortMapping(upnpControlUrl.c_str(), upnpServiceType.c_str(), portStr.c_str(), "UDP", nullptr);
#endif
}

bool NatMapper::tryNatPmpMap(uint16_t udpPort, std::string &extIp, std::string &err) {
  const std::string gw = findDefaultGatewayIpv4();
  if (gw.empty()) {
    err = "No default gateway for NAT-PMP";
    return false;
  }

  if (!net::ensureSocketsInitialized())
    return false;
  net::socket_t fd = ::socket(AF_INET, SOCK_DGRAM, 0);
  if (fd == net::INVALID_SOCK)
    return false;
  net::setRecvTimeoutMs(fd, 1500);

  sockaddr_in dst{};
  dst.sin_family = AF_INET;
  dst.sin_port = htons(5351);
  ::inet_pton(AF_INET, gw.c_str(), &dst.sin_addr);

  // Request 1: Public address (RFC 6886 op 0).
  uint8_t reqAddr[2] = {0, 0};
  net::sendTo(fd, reqAddr, sizeof(reqAddr), reinterpret_cast<sockaddr *>(&dst), sizeof(dst));
  uint8_t respAddr[16]{};
  net::ssize_type n = net::recvFrom(fd, respAddr, sizeof(respAddr), nullptr, nullptr);
  if (n >= 12 && respAddr[0] == 0 && respAddr[1] == 128 && respAddr[2] == 0 && respAddr[3] == 0) {
    in_addr ext{};
    std::memcpy(&ext.s_addr, &respAddr[8], 4);
    char buf[INET_ADDRSTRLEN]{};
    if (::inet_ntop(AF_INET, &ext, buf, sizeof(buf)))
      extIp = buf;
  }

  // Request 2: Map UDP port (RFC 6886 op 1, lease 3600s).
  uint8_t reqMap[12]{};
  reqMap[0] = 0; // version
  reqMap[1] = 1; // UDP
  const uint16_t netPort = htons(udpPort);
  std::memcpy(&reqMap[4], &netPort, 2);
  std::memcpy(&reqMap[6], &netPort, 2);
  const uint32_t lease = htonl(3600);
  std::memcpy(&reqMap[8], &lease, 4);

  net::sendTo(fd, reqMap, sizeof(reqMap), reinterpret_cast<sockaddr *>(&dst), sizeof(dst));
  uint8_t respMap[16]{};
  n = net::recvFrom(fd, respMap, sizeof(respMap), nullptr, nullptr);
  net::closeSocket(fd);

  if (n >= 16 && respMap[0] == 0 && respMap[1] == 129 && respMap[2] == 0 && respMap[3] == 0) {
    natPmpGateway = gw;
    activePort = udpPort;
    mappedViaNatPmp = true;
    return true;
  }
  err = "NAT-PMP not supported by router";
  return false;
}

void NatMapper::unmapNatPmp() {
  if (!mappedViaNatPmp || natPmpGateway.empty() || activePort == 0)
    return;
  if (!net::ensureSocketsInitialized())
    return;
  net::socket_t fd = ::socket(AF_INET, SOCK_DGRAM, 0);
  if (fd == net::INVALID_SOCK)
    return;
  sockaddr_in dst{};
  dst.sin_family = AF_INET;
  dst.sin_port = htons(5351);
  ::inet_pton(AF_INET, natPmpGateway.c_str(), &dst.sin_addr);

  uint8_t req[12]{};
  req[0] = 0;
  req[1] = 1;
  const uint16_t netPort = htons(activePort);
  std::memcpy(&req[4], &netPort, 2);
  net::sendTo(fd, req, sizeof(req), reinterpret_cast<sockaddr *>(&dst), sizeof(dst));
  net::closeSocket(fd);
}

void NatMapper::workerMain(uint16_t udpPort) {
  std::string lan4, pub6;
  discoverLocalAddresses(lan4, pub6);

  {
    std::lock_guard<std::mutex> lock(mutex);
    current.localIpv4 = lan4;
    current.globalIpv6 = pub6;
  }

  if (stopRequested)
    return;

  std::string extIp, upnpErr, pmpErr;
  if (tryUpnpMap(udpPort, extIp, upnpErr)) {
    std::lock_guard<std::mutex> lock(mutex);
    current.state = NatStatus::State::MappedUpnp;
    current.externalIpv4 = extIp;
    current.cgnatDetected = isCgnatOrPrivate(extIp);
    current.message = current.cgnatDetected
                          ? "UPnP mapped, but router WAN IP looks like CGNAT/double-NAT (use IPv6, LAN, or VPN)"
                          : "UPnP port open! Share your external IP:port with friends.";
    return;
  }

  if (stopRequested)
    return;

  if (tryNatPmpMap(udpPort, extIp, pmpErr)) {
    std::lock_guard<std::mutex> lock(mutex);
    current.state = NatStatus::State::MappedNatPmp;
    current.externalIpv4 = extIp;
    current.cgnatDetected = isCgnatOrPrivate(extIp);
    current.message = current.cgnatDetected
                          ? "NAT-PMP mapped, but router WAN IP looks like CGNAT/double-NAT (use IPv6, LAN, or VPN)"
                          : "NAT-PMP port open! Share your external IP:port with friends.";
    return;
  }

  std::lock_guard<std::mutex> lock(mutex);
  current.state = NatStatus::State::Failed;
  current.message = !pub6.empty()
                        ? "Auto IPv4 mapping unavailable (" + upnpErr + "); IPv6 & LAN connections work directly."
                        : "Auto port mapping unavailable (" + upnpErr + "). LAN works; enable UPnP or forward UDP " +
                              std::to_string(udpPort) + " for internet.";
}

} // namespace lve
