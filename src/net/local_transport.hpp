#pragma once

#include "transport.hpp"

// std
#include <deque>
#include <memory>
#include <mutex>
#include <vector>

namespace lve {

// Zero-socket, thread-safe in-memory bidirectional transport pair used when LveEngine runs an
// embedded GameServer (Singleplayer or Listen Server host).
class LocalTransportPair {
public:
  void sendToServer(std::vector<uint8_t> payload) {
    std::lock_guard<std::mutex> lock(mutex);
    if (!connected)
      return;
    toServer.push_back(TransportEvent{TransportEvent::Type::Packet, LOCAL_PEER, std::move(payload), "local"});
  }

  void sendToClient(std::vector<uint8_t> payload) {
    std::lock_guard<std::mutex> lock(mutex);
    if (!connected)
      return;
    toClient.push_back(TransportEvent{TransportEvent::Type::Packet, LOCAL_PEER, std::move(payload), "local"});
  }

  void connect() {
    std::lock_guard<std::mutex> lock(mutex);
    connected = true;
    toServer.push_back(TransportEvent{TransportEvent::Type::Connected, LOCAL_PEER, {}, "local"});
    toClient.push_back(TransportEvent{TransportEvent::Type::Connected, LOCAL_PEER, {}, "local"});
  }

  void disconnect() {
    std::lock_guard<std::mutex> lock(mutex);
    if (!connected)
      return;
    connected = false;
    toServer.push_back(TransportEvent{TransportEvent::Type::Disconnected, LOCAL_PEER, {}, "local"});
    toClient.push_back(TransportEvent{TransportEvent::Type::Disconnected, LOCAL_PEER, {}, "local"});
  }

  void pollServer(std::vector<TransportEvent> &out) {
    std::lock_guard<std::mutex> lock(mutex);
    while (!toServer.empty()) {
      out.push_back(std::move(toServer.front()));
      toServer.pop_front();
    }
  }

  void pollClient(std::vector<TransportEvent> &out) {
    std::lock_guard<std::mutex> lock(mutex);
    while (!toClient.empty()) {
      out.push_back(std::move(toClient.front()));
      toClient.pop_front();
    }
  }

private:
  std::mutex mutex;
  bool connected = false;
  std::deque<TransportEvent> toServer;
  std::deque<TransportEvent> toClient;
};

} // namespace lve
