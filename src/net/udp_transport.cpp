#include "udp_transport.hpp"

// POSIX / Linux
#include <arpa/inet.h>
#include <cerrno>
#include <cstring>
#include <fcntl.h>
#include <netdb.h>
#include <sys/socket.h>
#include <unistd.h>

// std
#include <algorithm>

namespace lve {

namespace {

constexpr uint32_t WIRE_MAGIC = 0x564F5831u; // "VOX1"
constexpr size_t WIRE_HEADER_SIZE = 16;

constexpr uint8_t FLAG_RELIABLE = 1u << 0;
constexpr uint8_t FLAG_PING = 1u << 1;
constexpr uint8_t FLAG_DISCONNECT = 1u << 2;
constexpr uint8_t FLAG_FRAGMENT = 1u << 3;
constexpr uint8_t FLAG_ACK_ONLY = 1u << 4;

bool seqGreater(uint16_t a, uint16_t b) {
  return static_cast<int16_t>(a - b) > 0;
}

void putU16(uint8_t *p, uint16_t v) {
  p[0] = static_cast<uint8_t>(v & 0xFFu);
  p[1] = static_cast<uint8_t>((v >> 8) & 0xFFu);
}

void putU32(uint8_t *p, uint32_t v) {
  for (int i = 0; i < 4; i++)
    p[i] = static_cast<uint8_t>((v >> (i * 8)) & 0xFFu);
}

uint16_t getU16(const uint8_t *p) { return static_cast<uint16_t>(p[0]) | (static_cast<uint16_t>(p[1]) << 8); }

uint32_t getU32(const uint8_t *p) {
  uint32_t v = 0;
  for (int i = 0; i < 4; i++)
    v |= static_cast<uint32_t>(p[i]) << (i * 8);
  return v;
}

} // namespace

UdpTransport::~UdpTransport() { close(); }

bool UdpTransport::openDualStackSocket(uint16_t port) {
  close();
  sockFd = ::socket(AF_INET6, SOCK_DGRAM, 0);
  if (sockFd < 0)
    return false;

  int v6only = 0;
  ::setsockopt(sockFd, IPPROTO_IPV6, IPV6_V6ONLY, &v6only, sizeof(v6only));
  int reuse = 1;
  ::setsockopt(sockFd, SOL_SOCKET, SO_REUSEADDR, &reuse, sizeof(reuse));

  int flags = ::fcntl(sockFd, F_GETFL, 0);
  if (flags >= 0)
    ::fcntl(sockFd, F_SETFL, flags | O_NONBLOCK);

  sockaddr_in6 bindAddr{};
  bindAddr.sin6_family = AF_INET6;
  bindAddr.sin6_addr = in6addr_any;
  bindAddr.sin6_port = htons(port);
  if (::bind(sockFd, reinterpret_cast<sockaddr *>(&bindAddr), sizeof(bindAddr)) < 0) {
    close();
    return false;
  }

  socklen_t len = sizeof(bindAddr);
  if (::getsockname(sockFd, reinterpret_cast<sockaddr *>(&bindAddr), &len) == 0)
    localPort = ntohs(bindAddr.sin6_port);
  else
    localPort = port;
  return true;
}

bool UdpTransport::listen(uint16_t port) {
  serverMode = true;
  return openDualStackSocket(port);
}

bool UdpTransport::connect(const std::string &host, uint16_t port) {
  serverMode = false;
  if (!openDualStackSocket(0))
    return false;

  // Strip optional brackets around IPv6 literal "[::1]".
  std::string cleanHost = host;
  if (cleanHost.size() >= 2 && cleanHost.front() == '[' && cleanHost.back() == ']')
    cleanHost = cleanHost.substr(1, cleanHost.size() - 2);

  addrinfo hints{};
  hints.ai_family = AF_UNSPEC;
  hints.ai_socktype = SOCK_DGRAM;
  addrinfo *res = nullptr;
  const std::string portStr = std::to_string(port);
  if (::getaddrinfo(cleanHost.c_str(), portStr.c_str(), &hints, &res) != 0 || !res) {
    close();
    return false;
  }

  sockaddr_in6 dest{};
  dest.sin6_family = AF_INET6;
  dest.sin6_port = htons(port);
  bool resolved = false;
  for (addrinfo *it = res; it != nullptr; it = it->ai_next) {
    if (it->ai_family == AF_INET6) {
      std::memcpy(&dest, it->ai_addr, sizeof(sockaddr_in6));
      resolved = true;
      break;
    }
    if (it->ai_family == AF_INET) {
      const auto *v4 = reinterpret_cast<const sockaddr_in *>(it->ai_addr);
      std::memset(&dest.sin6_addr, 0, sizeof(dest.sin6_addr));
      dest.sin6_addr.s6_addr[10] = 0xFF;
      dest.sin6_addr.s6_addr[11] = 0xFF;
      std::memcpy(&dest.sin6_addr.s6_addr[12], &v4->sin_addr, 4);
      dest.sin6_port = v4->sin_port;
      resolved = true;
      break;
    }
  }
  ::freeaddrinfo(res);

  if (!resolved) {
    close();
    return false;
  }

  PeerState peer{};
  peer.id = SERVER_PEER_ID;
  peer.addr = dest;
  peer.addrKey = makeAddrKey(dest);
  peer.displayAddr = formatAddr(dest);
  peer.lastRecv = Clock::now();
  peer.lastPingSent = Clock::now();
  addrToPeer[peer.addrKey] = peer.id;
  peers[peer.id] = std::move(peer);

  // Send an initial ping to establish the peer on the server.
  sendFrame(peers[SERVER_PEER_ID], FLAG_PING, 0, 0, 0, 0, nullptr, 0);
  return true;
}

void UdpTransport::close() {
  if (sockFd >= 0) {
    for (auto &[id, peer] : peers)
      sendFrame(peer, FLAG_DISCONNECT, 0, 0, 0, 0, nullptr, 0);
    ::close(sockFd);
    sockFd = -1;
  }
  localPort = 0;
  peers.clear();
  addrToPeer.clear();
}

void UdpTransport::disconnectPeer(PeerId peerId) {
  auto it = peers.find(peerId);
  if (it == peers.end())
    return;
  sendFrame(it->second, FLAG_DISCONNECT, 0, 0, 0, 0, nullptr, 0);
  addrToPeer.erase(it->second.addrKey);
  peers.erase(it);
}

std::string UdpTransport::peerAddress(PeerId peerId) const {
  auto it = peers.find(peerId);
  return it == peers.end() ? std::string{} : it->second.displayAddr;
}

std::string UdpTransport::makeAddrKey(const sockaddr_in6 &addr) {
  std::string key(sizeof(addr.sin6_addr) + sizeof(addr.sin6_port), '\0');
  std::memcpy(key.data(), &addr.sin6_addr, sizeof(addr.sin6_addr));
  std::memcpy(key.data() + sizeof(addr.sin6_addr), &addr.sin6_port, sizeof(addr.sin6_port));
  return key;
}

std::string UdpTransport::formatAddr(const sockaddr_in6 &addr) {
  char buf[INET6_ADDRSTRLEN]{};
  const uint16_t port = ntohs(addr.sin6_port);
  if (IN6_IS_ADDR_V4MAPPED(&addr.sin6_addr)) {
    in_addr v4{};
    std::memcpy(&v4, &addr.sin6_addr.s6_addr[12], 4);
    ::inet_ntop(AF_INET, &v4, buf, sizeof(buf));
    return std::string(buf) + ":" + std::to_string(port);
  }
  ::inet_ntop(AF_INET6, &addr.sin6_addr, buf, sizeof(buf));
  return "[" + std::string(buf) + "]:" + std::to_string(port);
}

void UdpTransport::sendRaw(const sockaddr_in6 &to, const std::vector<uint8_t> &bytes) {
  if (sockFd < 0 || bytes.empty())
    return;
  ::sendto(sockFd, bytes.data(), bytes.size(), 0, reinterpret_cast<const sockaddr *>(&to), sizeof(to));
}

void UdpTransport::sendFrame(PeerState &peer, uint8_t flags, uint16_t seq, uint16_t fragGroup, uint8_t fragIdx,
                             uint8_t fragCnt, const uint8_t *payload, size_t len) {
  std::vector<uint8_t> wire(WIRE_HEADER_SIZE + len);
  putU32(&wire[0], WIRE_MAGIC);
  wire[4] = flags;
  wire[5] = fragIdx;
  putU16(&wire[6], seq);
  putU16(&wire[8], peer.hasRecvSeq ? peer.lastRecvSeq : 0);
  putU32(&wire[10], peer.hasRecvSeq ? peer.recvAckBits : 0);
  putU16(&wire[14], (static_cast<uint16_t>(fragCnt) << 8) | (fragGroup & 0xFFu));
  if (len > 0 && payload)
    std::memcpy(&wire[WIRE_HEADER_SIZE], payload, len);

  sendRaw(peer.addr, wire);
  peer.ackDirty = false;

  if (flags & FLAG_RELIABLE) {
    PendingReliable pr{};
    pr.seq = seq;
    pr.wirePacket = std::move(wire);
    pr.lastSent = Clock::now();
    peer.unacked[seq] = std::move(pr);
  }
}

void UdpTransport::send(PeerId peerId, Channel channel, const std::vector<uint8_t> &payload) {
  auto it = peers.find(peerId);
  if (it == peers.end())
    return;
  PeerState &peer = it->second;

  if (channel == Channel::Unreliable) {
    if (payload.size() > MAX_FRAGMENT_PAYLOAD)
      return;
    sendFrame(peer, 0, 0, 0, 0, 0, payload.data(), payload.size());
    return;
  }

  // Reliable channel: fragment if payload exceeds MAX_FRAGMENT_PAYLOAD.
  if (payload.size() <= MAX_FRAGMENT_PAYLOAD) {
    const uint16_t seq = peer.nextSendSeq++;
    if (peer.nextSendSeq == 0)
      peer.nextSendSeq = 1;
    sendFrame(peer, FLAG_RELIABLE, seq, 0, 0, 0, payload.data(), payload.size());
    return;
  }

  const size_t totalFrags = (payload.size() + MAX_FRAGMENT_PAYLOAD - 1) / MAX_FRAGMENT_PAYLOAD;
  if (totalFrags > 250)
    return;
  const uint16_t groupId = peer.nextFragGroup++;
  for (size_t i = 0; i < totalFrags; i++) {
    const size_t offset = i * MAX_FRAGMENT_PAYLOAD;
    const size_t chunk = std::min(MAX_FRAGMENT_PAYLOAD, payload.size() - offset);
    // Prefix reliable fragment body with 4-byte [groupId(2), fragIdx(1), fragCount(1)] so ordered
    // reliable delivery reassembles cleanly even across wraps.
    std::vector<uint8_t> body(4 + chunk);
    putU16(&body[0], groupId);
    body[2] = static_cast<uint8_t>(i);
    body[3] = static_cast<uint8_t>(totalFrags);
    std::memcpy(&body[4], payload.data() + offset, chunk);

    const uint16_t seq = peer.nextSendSeq++;
    if (peer.nextSendSeq == 0)
      peer.nextSendSeq = 1;
    sendFrame(peer, FLAG_RELIABLE | FLAG_FRAGMENT, seq, groupId, static_cast<uint8_t>(i),
              static_cast<uint8_t>(totalFrags), body.data(), body.size());
  }
}

void UdpTransport::processAcks(PeerState &peer, uint16_t ack, uint32_t ackBits) {
  if (ack == 0)
    return;
  for (auto it = peer.unacked.begin(); it != peer.unacked.end();) {
    const uint16_t seq = it->first;
    bool acked = false;
    if (seq == ack) {
      acked = true;
    } else if (seqGreater(ack, seq)) {
      const uint16_t diff = static_cast<uint16_t>(ack - seq);
      if (diff >= 1 && diff <= 32 && ((ackBits >> (diff - 1)) & 1u))
        acked = true;
    }
    if (acked)
      it = peer.unacked.erase(it);
    else
      ++it;
  }
}

void UdpTransport::handleReliableBody(PeerState &peer, const uint8_t *body, size_t len, std::vector<TransportEvent> &out) {
  if (len == 0)
    return;
  const uint8_t isFrag = body[0];
  const uint8_t *data = body + 1;
  const size_t dataLen = len - 1;
  if (!isFrag) {
    out.push_back(TransportEvent{TransportEvent::Type::Packet, peer.id,
                                 std::vector<uint8_t>(data, data + dataLen), peer.displayAddr});
    return;
  }
  if (dataLen < 4)
    return;
  const uint16_t groupId = getU16(&data[0]);
  const uint8_t fragIdx = data[2];
  const uint8_t fragCnt = data[3];
  if (fragCnt == 0 || fragIdx >= fragCnt)
    return;

  auto &asmEntry = peer.fragGroups[groupId];
  if (asmEntry.total == 0) {
    asmEntry.total = fragCnt;
    asmEntry.parts.resize(fragCnt);
    asmEntry.created = Clock::now();
  }
  if (asmEntry.total == fragCnt && asmEntry.parts[fragIdx].empty()) {
    asmEntry.parts[fragIdx].assign(data + 4, data + dataLen);
    asmEntry.received++;
  }
  if (asmEntry.received == asmEntry.total) {
    std::vector<uint8_t> full;
    for (const auto &p : asmEntry.parts)
      full.insert(full.end(), p.begin(), p.end());
    peer.fragGroups.erase(groupId);
    out.push_back(TransportEvent{TransportEvent::Type::Packet, peer.id, std::move(full), peer.displayAddr});
  }
}

void UdpTransport::deliverOrdered(PeerState &peer, const std::vector<uint8_t> &frameBody,
                                  std::vector<TransportEvent> &out) {
  handleReliableBody(peer, frameBody.data(), frameBody.size(), out);
}

void UdpTransport::handleIncoming(const sockaddr_in6 &from, const uint8_t *data, size_t len,
                                  std::vector<TransportEvent> &out) {
  if (len < WIRE_HEADER_SIZE || getU32(&data[0]) != WIRE_MAGIC)
    return;

  const uint8_t flags = data[4];
  const uint16_t seq = getU16(&data[6]);
  const uint16_t ack = getU16(&data[8]);
  const uint32_t ackBits = getU32(&data[10]);

  const std::string key = makeAddrKey(from);
  auto it = addrToPeer.find(key);
  if (it == addrToPeer.end()) {
    if (!serverMode || (flags & FLAG_DISCONNECT))
      return;
    PeerState peer{};
    peer.id = nextPeerId++;
    peer.addr = from;
    peer.addrKey = key;
    peer.displayAddr = formatAddr(from);
    peer.lastRecv = Clock::now();
    peer.lastPingSent = Clock::now();
    addrToPeer[key] = peer.id;
    peers[peer.id] = peer;
    out.push_back(TransportEvent{TransportEvent::Type::Connected, peer.id, {}, peer.displayAddr});
    it = addrToPeer.find(key);
  }

  PeerState &peer = peers[it->second];
  peer.lastRecv = Clock::now();
  processAcks(peer, ack, ackBits);

  if (flags & FLAG_DISCONNECT) {
    const PeerId pid = peer.id;
    const std::string addrStr = peer.displayAddr;
    addrToPeer.erase(peer.addrKey);
    peers.erase(pid);
    out.push_back(TransportEvent{TransportEvent::Type::Disconnected, pid, {}, addrStr});
    return;
  }

  if (flags & FLAG_PING) {
    peer.ackDirty = true;
    return;
  }
  if (flags & FLAG_ACK_ONLY)
    return;

  const uint8_t *payload = data + WIRE_HEADER_SIZE;
  const size_t payloadLen = len - WIRE_HEADER_SIZE;

  if (!(flags & FLAG_RELIABLE)) {
    out.push_back(TransportEvent{TransportEvent::Type::Packet, peer.id,
                                 std::vector<uint8_t>(payload, payload + payloadLen), peer.displayAddr});
    return;
  }

  // Track reliable ACK history.
  if (!peer.hasRecvSeq) {
    peer.hasRecvSeq = true;
    peer.lastRecvSeq = seq;
    peer.recvAckBits = 0;
  } else if (seqGreater(seq, peer.lastRecvSeq)) {
    const uint16_t diff = static_cast<uint16_t>(seq - peer.lastRecvSeq);
    if (diff <= 32)
      peer.recvAckBits = (peer.recvAckBits << diff) | (1u << (diff - 1));
    else
      peer.recvAckBits = 0;
    peer.lastRecvSeq = seq;
  } else if (seq != peer.lastRecvSeq) {
    const uint16_t diff = static_cast<uint16_t>(peer.lastRecvSeq - seq);
    if (diff >= 1 && diff <= 32)
      peer.recvAckBits |= (1u << (diff - 1));
  }
  peer.ackDirty = true;

  // Ordered delivery buffer.
  if (seqGreater(peer.nextExpectedRecvSeq, seq))
    return; // duplicate already delivered

  std::vector<uint8_t> tagged(1 + payloadLen);
  tagged[0] = (flags & FLAG_FRAGMENT) ? 1u : 0u;
  if (payloadLen > 0)
    std::memcpy(&tagged[1], payload, payloadLen);

  if (seq == peer.nextExpectedRecvSeq) {
    deliverOrdered(peer, tagged, out);
    peer.nextExpectedRecvSeq++;
    if (peer.nextExpectedRecvSeq == 0)
      peer.nextExpectedRecvSeq = 1;
    while (true) {
      auto oit = peer.outOfOrder.find(peer.nextExpectedRecvSeq);
      if (oit == peer.outOfOrder.end())
        break;
      auto body = std::move(oit->second);
      peer.outOfOrder.erase(oit);
      deliverOrdered(peer, body, out);
      peer.nextExpectedRecvSeq++;
      if (peer.nextExpectedRecvSeq == 0)
        peer.nextExpectedRecvSeq = 1;
    }
  } else if (peer.outOfOrder.size() < 256) {
    peer.outOfOrder.emplace(seq, std::move(tagged));
  }
}

void UdpTransport::poll(std::vector<TransportEvent> &out) {
  if (sockFd < 0)
    return;

  uint8_t buf[2048];
  while (true) {
    sockaddr_in6 from{};
    socklen_t fromLen = sizeof(from);
    const ssize_t n = ::recvfrom(sockFd, buf, sizeof(buf), 0, reinterpret_cast<sockaddr *>(&from), &fromLen);
    if (n <= 0) {
      if (errno == EAGAIN || errno == EWOULDBLOCK)
        break;
      break;
    }
    handleIncoming(from, buf, static_cast<size_t>(n), out);
  }

  const auto now = Clock::now();
  std::vector<PeerId> timedOut;
  for (auto &[id, peer] : peers) {
    const float sinceRecv = std::chrono::duration<float>(now - peer.lastRecv).count();
    if (sinceRecv > 10.f) {
      timedOut.push_back(id);
      continue;
    }

    // Retransmit unacked reliable frames after 120ms.
    for (auto &[seq, pr] : peer.unacked) {
      if (std::chrono::duration<float>(now - pr.lastSent).count() >= 0.12f) {
        // Refresh piggybacked ACK fields before resending.
        putU16(&pr.wirePacket[8], peer.hasRecvSeq ? peer.lastRecvSeq : 0);
        putU32(&pr.wirePacket[10], peer.hasRecvSeq ? peer.recvAckBits : 0);
        sendRaw(peer.addr, pr.wirePacket);
        pr.lastSent = now;
        peer.ackDirty = false;
      }
    }

    if (peer.ackDirty) {
      sendFrame(peer, FLAG_ACK_ONLY, 0, 0, 0, 0, nullptr, 0);
    } else if (std::chrono::duration<float>(now - peer.lastPingSent).count() >= 1.f) {
      sendFrame(peer, FLAG_PING, 0, 0, 0, 0, nullptr, 0);
      peer.lastPingSent = now;
    }
  }

  for (PeerId id : timedOut) {
    auto it = peers.find(id);
    if (it != peers.end()) {
      const std::string addrStr = it->second.displayAddr;
      addrToPeer.erase(it->second.addrKey);
      peers.erase(it);
      out.push_back(TransportEvent{TransportEvent::Type::Disconnected, id, {}, addrStr});
    }
  }
}

} // namespace lve
