#pragma once

#include "world/server_world.hpp"

// libs
#include <glm/glm.hpp>

// std
#include <cstdint>
#include <optional>
#include <utility>
#include <vector>

namespace lve {

struct BoatSnapshot {
  uint32_t id = 0;
  glm::vec3 pos{0.f}; // bottom-centre of hull (-Y up)
  float yaw = 0.f;    // facing +Z rotated around Y
  float paddlePhase = 0.f;
  float hurtTimer = 0.f;
  uint32_t riderPlayerId = 0; // 0 = empty
};

// Headless simulation of rideable wooden boats:
// - Floats cleanly on water surface with fast rowing (~8.5 b/s) and smooth steering.
// - Scoots slowly on land (~1.8 b/s) and glides fast on ice (~16 b/s, Minecraft-style!).
// - Supports mounting, steering/throttle input, dismounting, and breaking back into OAK_BOAT.
class BoatSim {
public:
  static constexpr float WIDTH = 1.35f;
  static constexpr float HEIGHT = 0.56f;

  uint32_t spawn(glm::vec3 pos, float yaw);
  void clear() { boats.clear(); }

  void update(float dt, ServerWorld &world);

  // Mounts `playerId` onto `boatId` (if empty). Returns true on success.
  bool mount(uint32_t boatId, uint32_t playerId);
  // Dismounts `playerId` from any boat; returns safe dismount feet position if was mounted.
  std::optional<glm::vec3> dismount(uint32_t playerId);
  // Sets rider's steering input (throttle in [-1, 1], steer in [-1, 1]).
  void setRiderInput(uint32_t playerId, float throttle, float steer);

  // Returns the boat ridden by `playerId`, if any.
  const BoatSnapshot *boatForRider(uint32_t playerId) const;
  glm::vec3 riderSeatFeet(const BoatSnapshot &boat) const { return boat.pos + glm::vec3{0.f, -0.18f, 0.f}; }

  // Raycasts against boats; returns {boatId, distance}.
  static std::optional<std::pair<uint32_t, float>> raycastSnapshots(const std::vector<BoatSnapshot> &snaps,
                                                                    glm::vec3 origin, glm::vec3 direction,
                                                                    float maxDistance);
  std::optional<std::pair<uint32_t, float>> raycast(glm::vec3 origin, glm::vec3 direction, float maxDistance) const;

  // Damages a boat (breaks after 2 hits, or 1 hit in creative). Returns true if destroyed and sets `posOut`.
  bool hit(uint32_t boatId, bool instantBreak, glm::vec3 &posOut, uint32_t &ejectedRiderOut);

  std::vector<BoatSnapshot> snapshots() const;
  void restoreFromSnapshots(const std::vector<BoatSnapshot> &saved);
  size_t count() const { return boats.size(); }

private:
  struct Boat {
    BoatSnapshot snap{};
    glm::vec3 vel{0.f};
    float yawVel = 0.f;
    float throttle = 0.f;
    float steer = 0.f;
    int hits = 0;
    bool onGround = false;
  };

  bool collides(ServerWorld &world, glm::vec3 pos) const;
  bool moveAxis(ServerWorld &world, Boat &b, int axis, float delta);

  std::vector<Boat> boats;
  uint32_t nextId = 1;
};

} // namespace lve
