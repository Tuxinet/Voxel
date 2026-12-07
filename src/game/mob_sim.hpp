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

enum class MobKind : uint8_t {
  Ballefar = 0,
  WildBoar = 1,
  BallefarWelder = 2,
  BallefarMechanic = 3,
  Villager = 4, // simulated by VillagerSim, not MobSim
  PogoDogo = 5,  // a dog bouncing around a city on a pogo stick (at most one per city)
};

struct MobPlayerTarget {
  uint32_t playerId = 0;
  glm::vec3 feet{0.f};
  bool creative = false;
};

struct MobAttackEvent {
  uint32_t playerId = 0;
  float damage = 0.f;
  glm::vec3 knockback{0.f};
  MobKind attackerKind = MobKind::BallefarMechanic;
};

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
  float lighterRaise = 0.f; // 0..1 (BALLEFAR lighter / Welder arc / Mechanic wrench swing / Pogo-Dogo spring squash)
  float lean = 0.f;         // Pogo-Dogo: forward tilt of the stick (radians)
  float health = 10.f;
  uint32_t variant = 0; // villagers: look seed + role (villager_look.hpp)
  uint8_t pose = 0;     // villagers: VillagerPose; Pogo-Dogo: frontflip progress 1..255 (0 = not flipping)
};

// Headless Vulkan-free mob simulation running on GameServer.
// Supports BALLEFAR, WildBoar, BallefarWelder (blue welding arc), and BallefarMechanic (provokable wrench fighter).
class MobSim {
public:
  static constexpr float BALLEFAR_WIDTH = 0.6f;
  static constexpr float BALLEFAR_HEIGHT = 1.8f;
  static constexpr float BOAR_WIDTH = 0.85f;
  static constexpr float BOAR_HEIGHT = 0.9f;
  static constexpr float POGO_WIDTH = 0.6f;
  static constexpr float POGO_HEIGHT = 1.45f;

  void update(float dt, ServerWorld &world, const std::vector<MobPlayerTarget> &players, float daylightNow,
              std::vector<MobAttackEvent> *attacksOut = nullptr);
  void update(float dt, ServerWorld &world, const std::vector<glm::vec3> &playerPositions, float daylightNow);

  // Raycasts against all living mobs; returns {mobId, distance}.
  std::optional<std::pair<uint32_t, float>> raycast(glm::vec3 origin, glm::vec3 direction, float maxDistance) const;

  // Deals `damage` to mob `id` with knockback away from `from`. If the mob dies, populates `dropsOut`
  // with its loot items and sets `deathPosOut`. Returns true if a living mob was hit.
  bool hit(uint32_t id, glm::vec3 from, float damage, std::vector<ItemStack> &dropsOut, glm::vec3 &deathPosOut,
           uint32_t attackerPlayerId = 0);

  void spawnAt(MobKind kind, glm::vec3 feet, float yaw);
  void clear() { mobs.clear(); }

  std::vector<MobSnapshot> snapshots() const;
  size_t count() const { return mobs.size(); }

  static float widthOf(MobKind kind) {
    return kind == MobKind::WildBoar ? BOAR_WIDTH : kind == MobKind::PogoDogo ? POGO_WIDTH : BALLEFAR_WIDTH;
  }
  static float heightOf(MobKind kind) {
    return kind == MobKind::WildBoar ? BOAR_HEIGHT : kind == MobKind::PogoDogo ? POGO_HEIGHT : BALLEFAR_HEIGHT;
  }
  static const char *displayName(MobKind kind);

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
    uint32_t aggroPlayerId = 0;
    float aggroTimer = 0.f;
    float attackCooldown = 0.f;
    float swingAnim = 0.f;
    bool onGround = false;
    bool blocked = false;
    uint32_t rng = 1;
    // Pogo-Dogo: the city it belongs to (cityKey != 0) and its street grid, which it stays on;
    // time spent on the ground in the current bounce (spring compressing, then launching) and
    // the smoothed tilt of the stick.
    uint64_t cityKey = 0;
    IRect cityCore{};
    float pogoGround = 0.f;
    float pogoSquash = 0.f;
    float lean = 0.f;
    float flipTime = -1.f; // >= 0 while doing a frontflip (seconds since take-off)
    float flipCooldown = 0.f;
  };

  void trySpawn(ServerWorld &world, const std::vector<MobPlayerTarget> &players, float daylight);
  // At most one Pogo-Dogo per city: spawns one on a street of a city near `anchor` that has none.
  bool trySpawnPogoDogo(ServerWorld &world, glm::vec3 anchor, const std::vector<MobPlayerTarget> &players);
  void thinkPogoDogo(Mob &mob, float dt, ServerWorld &world);
  float brightness(ServerWorld &world, glm::ivec3 cell, float daylight) const;
  float lighterRaise(const Mob &mob) const;
  void think(Mob &mob, float dt, ServerWorld &world, const std::vector<MobPlayerTarget> &players,
             std::vector<MobAttackEvent> *attacksOut);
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
