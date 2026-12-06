#pragma once

#include "transport.hpp"

// std
#include <chrono>
#include <cstdint>
#include <map>
#include <string>
#include <unordered_map>
#include <vector>

#include "socket_compat.hpp"

namespace lve {

// Dual-stack IPv4/IPv6 non-blocking UDP transport with:
// - Unreliable channel (fast 20 Hz state snapshots)
// - Reliable-ordered channel (sequence numbers, 32-bit ACK bitfield, retransmit, auto-fragmentation)
// - Heartbeat keepalives and idle timeout disconnect
class UdpTransport {
public:
  static constexpr size_t MAX_FRAGMENT_PAYLOAD = 1050;
  static constexpr uint16_t SERVER_PEER_ID = 1;

  UdpTransport() = default;
  ~UdpTransport();

  UdpTransport(const UdpTransport &) = delete;
  UdpTransport &operator=(const UdpTransport &) = delete;

  // Server mode: binds dual-stack UDP socket on `port` (0 picks an ephemeral port).
  bool listen(uint16_t port);
  // Client mode: binds ephemeral dual-stack socket and opens connection to `host:port`.
  bool connect(const std::string &host, uint16_t port);
  void close();

  bool isOpen() const { return sockFd != net::INVALID_SOCK; }
  bool isServer() const { return serverMode; }
  uint16_t boundPort() const { return localPort; }

  void send(PeerId peer, Channel channel, const std::vector<uint8_t> &payload);
  void disconnectPeer(PeerId peer);

  // Processes incoming datagrams, retransmits unacked reliable packets, sends keepalives,
  // and appends events to `out`.
  void poll(std::vector<TransportEvent> &out);

  std::string peerAddress(PeerId peer) const;

private:
  using Clock = std::chrono::steady_clock;
  using TimePoint = Clock::time_point;

  struct PendingReliable {
    uint16_t seq = 0;
    std::vector<uint8_t> wirePacket;
    TimePoint lastSent{};
  };

  struct FragAssembly {
    uint8_t total = 0;
    uint8_t received = 0;
    std::vector<std::vector<uint8_t>> parts;
    TimePoint created{};
  };

  struct PeerState {
    PeerId id = INVALID_PEER;
    sockaddr_in6 addr{};
    std::string addrKey;
    std::string displayAddr;
    TimePoint lastRecv{};
    TimePoint lastPingSent{};

    // Reliable-ordered send/recv state.
    uint16_t nextSendSeq = 1;
    uint16_t nextExpectedRecvSeq = 1;
    uint16_t lastRecvSeq = 0;
    uint32_t recvAckBits = 0;
    bool hasRecvSeq = false;
    bool ackDirty = false;

    uint16_t nextFragGroup = 1;
    std::map<uint16_t, PendingReliable> unacked;
    std::map<uint16_t, std::vector<uint8_t>> outOfOrder; // reliable frames waiting for gap fill
    std::map<uint16_t, FragAssembly> fragGroups;
  };

  bool openDualStackSocket(uint16_t port);
  void sendRaw(const sockaddr_in6 &to, const std::vector<uint8_t> &bytes);
  void sendFrame(PeerState &peer, uint8_t flags, uint16_t seq, uint16_t fragGroup, uint8_t fragIdx, uint8_t fragCnt,
                 const uint8_t *payload, size_t len);
  void handleIncoming(const sockaddr_in6 &from, const uint8_t *data, size_t len, std::vector<TransportEvent> &out);
  void processAcks(PeerState &peer, uint16_t ack, uint32_t ackBits);
  void deliverOrdered(PeerState &peer, const std::vector<uint8_t> &frameBody, std::vector<TransportEvent> &out);
  void handleReliableBody(PeerState &peer, const uint8_t *body, size_t len, std::vector<TransportEvent> &out);

  static std::string makeAddrKey(const sockaddr_in6 &addr);
  static std::string formatAddr(const sockaddr_in6 &addr);

  net::socket_t sockFd = net::INVALID_SOCK;
  bool serverMode = false;
  uint16_t localPort = 0;
  PeerId nextPeerId = 2;

  std::unordered_map<PeerId, PeerState> peers;
  std::unordered_map<std::string, PeerId> addrToPeer;
};

} // namespace lve
