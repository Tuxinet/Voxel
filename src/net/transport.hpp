#pragma once

// std
#include <cstdint>
#include <string>
#include <vector>

namespace lve {

using PeerId = uint32_t;
constexpr PeerId INVALID_PEER = 0;
constexpr PeerId LOCAL_PEER = 1;

enum class Channel : uint8_t { Unreliable = 0, Reliable = 1 };

struct TransportEvent {
  enum class Type : uint8_t { Connected, Disconnected, Packet };
  Type type = Type::Packet;
  PeerId peer = INVALID_PEER;
  std::vector<uint8_t> payload;
  std::string address;
};

} // namespace lve
