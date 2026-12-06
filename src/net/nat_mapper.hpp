#pragma once

// std
#include <atomic>
#include <cstdint>
#include <mutex>
#include <string>
#include <thread>

namespace lve {

struct NatStatus {
  enum class State : uint8_t { Idle, Mapping, MappedUpnp, MappedNatPmp, Failed };

  State state = State::Idle;
  uint16_t mappedPort = 0;
  std::string localIpv4;
  std::string externalIpv4;
  std::string globalIpv6;
  bool cgnatDetected = false;
  std::string message;
};

// Asynchronous zero-port-forwarding NAT mapper:
// 1. Discovers local LAN IPv4 & global IPv6 via getifaddrs().
// 2. Attempts UPnP IGD UDP port mapping via miniupnpc (when compiled with LVE_HAS_MINIUPNPC).
// 3. Falls back to raw NAT-PMP (RFC 6886) against the default gateway (:5351).
// 4. Detects CGNAT (100.64.0.0/10) or double-NAT private WAN IPs and reports a clear status.
// 5. Cleans up the router mapping on stop() / destruction.
class NatMapper {
public:
  NatMapper() = default;
  ~NatMapper();

  NatMapper(const NatMapper &) = delete;
  NatMapper &operator=(const NatMapper &) = delete;

  void startAsync(uint16_t udpPort);
  void stop();

  NatStatus status() const;

private:
  void workerMain(uint16_t udpPort);
  bool tryUpnpMap(uint16_t udpPort, std::string &extIp, std::string &err);
  void unmapUpnp();
  bool tryNatPmpMap(uint16_t udpPort, std::string &extIp, std::string &err);
  void unmapNatPmp();

  static void discoverLocalAddresses(std::string &outIpv4, std::string &outIpv6);
  static bool isCgnatOrPrivate(const std::string &ipv4);

  mutable std::mutex mutex;
  NatStatus current{};
  std::atomic<bool> stopRequested{false};
  std::thread worker;

  // Stored mapping state for clean unmap.
  uint16_t activePort = 0;
  bool mappedViaUpnp = false;
  bool mappedViaNatPmp = false;
  std::string upnpControlUrl;
  std::string upnpServiceType;
  std::string natPmpGateway;
};

} // namespace lve
