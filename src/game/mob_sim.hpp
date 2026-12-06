#pragma once

#include "item_types.hpp"
#include "world/server_world.hpp"

// libs
#include <glm/glm.hpp>

// std
#include <cstdint>
#include <optional>
#include <utility>
#include <vector>

namespace lve {

enum class MobKind : uint8_t { Ballefar = 0, WildBoar = 1 };

// Network/render snapshot of a single mob.
struct MobSnapshot {
  uint32_t id = 0;
  MobKind kind = MobKind::Ballefar;
  glm::vec3 feet{0.f};
  float yaw = 0.f;
  float headYaw = 0.f;
  float walkPhase = 0.f;
  float hurtTimer = 0.f;
  float deathTimer = -1.f;
  float lighterRaise = 0.f; // 0..1 (BALLEFAR lighter animation)
  float health = 10.f;
};

// Headless Vulkan-free mob simulation running on GameServer.
// Supports BALLEFAR (underground, prefers darkness, shows lit lighter when players approach)
// and WildBoar (passive surface animal on grass in daylight, drops raw porkchop + leather).
class MobSim {
public:
  static constexpr float BALLEFAR_WIDTH = 0.6f;
  static constexpr float BALLEFAR_HEIGHT = 1.8f;
  static constexpr float BOAR_WIDTH = 0.85f;
  static constexpr float BOAR_HEIGHT = 0.9f;

  void update(float dt, ServerWorld &world, const std::vector<glm::vec3> &playerPositions, float daylightNow);

  // Raycasts against all living mobs; returns {mobId, distance}.
  std::optional<std::pair<uint32_t, float>> raycast(glm::vec3 origin, glm::vec3 direction, float maxDistance) const;

  // Deals `damage` to mob `id` with knockback away from `from`. If the mob dies, populates `dropsOut`
  // with its loot items and sets `deathPosOut`. Returns true if a living mob was hit.
  bool hit(uint32_t id, glm::vec3 from, float damage, std::vector<ItemStack> &dropsOut, glm::vec3 &deathPosOut);

  void spawnAt(MobKind kind, glm::vec3 feet, float yaw);
  void clear() { mobs.clear(); }

  std::vector<MobSnapshot> snapshots() const;
  size_t count() const { return mobs.size(); }

  static float widthOf(MobKind kind) { return kind == MobKind::Ballefar ? BALLEFAR_WIDTH : BOAR_WIDTH; }
  static float heightOf(MobKind kind) { return kind == MobKind::Ballefar ? BALLEFAR_HEIGHT : BOAR_HEIGHT; }

private:
  struct Mob {
    uint32_t id = 0;
    MobKind kind = MobKind::Ballefar;
    glm::vec3 feet{0.f};
    glm::vec3 velocity{0.f};
    float yaw = 0.f;
    float targetYaw = 0.f;
    glm::vec2 wish{0.f};
    float stateTimer = 0.f;
    float fleeTimer = 0.f;
    float hurtTimer = 0.f;
    float walkPhase = 0.f;
    float deathTimer = -1.f;
    float lighterTime = -1.f;
    float lighterDuration = 0.f;
    float lighterCooldown = 0.f;
    float headYaw = 0.f;
    float health = 10.f;
    bool onGround = false;
    bool blocked = false;
    uint32_t rng = 1;
  };

  void trySpawn(ServerWorld &world, const std::vector<glm::vec3> &playerPositions, float daylight);
  float brightness(ServerWorld &world, glm::ivec3 cell, float daylight) const;
  float lighterRaise(const Mob &mob) const;
  void think(Mob &mob, float dt, ServerWorld &world, const std::vector<glm::vec3> &playerPositions);
  void physics(Mob &mob, float dt, ServerWorld &world);
  bool collides(ServerWorld &world, MobKind kind, glm::vec3 feet) const;
  bool moveAxis(ServerWorld &world, Mob &mob, int axis, float delta);
  static float random01(uint32_t &state);

  std::vector<Mob> mobs;
  uint32_t nextId = 1;
  float daylight = 1.f;
  float spawnTimer = 0.f;
  uint32_t spawnRng = 12345u;
};

} // namespace lve
