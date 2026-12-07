#pragma once

#include "item_types.hpp"
#include "world/server_world.hpp"
#include "world/troll_cave.hpp"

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
  Trollgeir = 6,  // a huge troll living in a mountain cave (world/troll_cave.hpp), one per cave
};

// Trollgeir's MobSnapshot::pose: the activity in bits 0-2, TROLL_CARRYING when he drags prey,
// and the roast's doneness (0..15) in bits 4-7 while grilling. MobSnapshot::variant is his height
// in millimetres.
enum class TrollPose : uint8_t { Stand = 0, Sleep = 1, Grill = 2, Feast = 3 };
constexpr uint8_t TROLL_CARRYING = 0x08;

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
  uint8_t pose = 0;     // villagers: VillagerPose; Pogo-Dogo: frontflip progress 1..255 (0 = not flipping);
                        // Trollgeir: TrollPose | TROLL_CARRYING | doneness << 4
};

// Headless Vulkan-free mob simulation running on GameServer.
// Supports BALLEFAR, WildBoar, BallefarWelder (blue welding arc), and BallefarMechanic (provokable wrench fighter).
class MobSim {
public:
  static constexpr float BALLEFAR_WIDTH = 0.6f;
  static constexpr float BALLEFAR_HEIGHT = 1.8f;
  static constexpr float BOAR_WIDTH = 0.85f;
  static constexpr float BOAR_HEIGHT = 0.9f;
  static constexpr float TROLL_WIDTH_PER_HEIGHT = 0.3f; // hitbox width / height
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
    return kind == MobKind::WildBoar    ? BOAR_WIDTH
           : kind == MobKind::PogoDogo  ? POGO_WIDTH
           : kind == MobKind::Trollgeir ? 9.f * TROLL_WIDTH_PER_HEIGHT
                                        : BALLEFAR_WIDTH;
  }
  static float heightOf(MobKind kind) {
    return kind == MobKind::WildBoar    ? BOAR_HEIGHT
           : kind == MobKind::PogoDogo  ? POGO_HEIGHT
           : kind == MobKind::Trollgeir ? 9.f
                                        : BALLEFAR_HEIGHT;
  }
  // Size of a particular mob (trolls vary: their height is in `variant`).
  static float heightOf(const MobSnapshot &m) {
    return m.kind == MobKind::Trollgeir && m.variant ? static_cast<float>(m.variant) / 1000.f : heightOf(m.kind);
  }
  static float widthOf(const MobSnapshot &m) {
    return m.kind == MobKind::Trollgeir ? heightOf(m) * TROLL_WIDTH_PER_HEIGHT : widthOf(m.kind);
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
    // Size (0 = by kind; set for trolls).
    float width = 0.f, height = 0.f;
    // Trollgeir: his cave, what he's doing, the route he's following (world x/z waypoints), the
    // prey he chases, and how stuck he is.
    TrollCave cave{};
    uint8_t trollMode = 0;
    bool carrying = false;
    float modeTimer = 0.f;
    uint32_t preyId = 0;
    uint32_t ignoredPreyId = 0; // a boar he gave up on (out of reach), left alone for a while
    float ignoreTimer = 0.f;
    std::vector<glm::vec2> route;
    size_t routeIndex = 0;
    glm::vec2 roamTarget{0.f};
    float progressTimer = 0.f, progressBest = 0.f, stuckTime = 0.f, detourTimer = 0.f, detourSide = 1.f;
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
  // One Trollgeir per troll cave near a player (none for a while after one was killed).
  bool trySpawnTroll(ServerWorld &world, const std::vector<MobPlayerTarget> &players, float daylight);
  void thinkTroll(Mob &mob, float dt, ServerWorld &world, const std::vector<MobPlayerTarget> &players,
                  std::vector<MobAttackEvent> *attacksOut);
  // Sets the troll's route from where he is to cave-local (u, v), through the tunnel and around
  // the fire as needed; `outside` routes out of the mouth instead.
  void routeTroll(Mob &mob, glm::vec2 targetLocal, bool outside);
  // Steers along the route; true once the last waypoint is reached.
  bool followRoute(Mob &mob, float dt, float speed, ServerWorld &world);
  static float mobWidth(const Mob &m) { return m.width > 0.f ? m.width : widthOf(m.kind); }
  static float mobHeight(const Mob &m) { return m.height > 0.f ? m.height : heightOf(m.kind); }
  float brightness(ServerWorld &world, glm::ivec3 cell, float daylight) const;
  float lighterRaise(const Mob &mob) const;
  void think(Mob &mob, float dt, ServerWorld &world, const std::vector<MobPlayerTarget> &players,
             std::vector<MobAttackEvent> *attacksOut);
  void physics(Mob &mob, float dt, ServerWorld &world);
  bool collides(ServerWorld &world, MobKind kind, glm::vec3 feet) const {
    return collidesBox(world, widthOf(kind), heightOf(kind), feet);
  }
  bool collidesBox(ServerWorld &world, float width, float height, glm::vec3 feet) const;
  bool moveAxis(ServerWorld &world, Mob &mob, int axis, float delta);
  static float random01(uint32_t &state);

  std::vector<Mob> mobs;
  uint32_t nextId = 1;
  float daylight = 1.f;
  float spawnTimer = 0.f;
  uint32_t spawnRng = 12345u;
  std::vector<std::pair<uint64_t, float>> trollRespawn; // cave key -> seconds until a new troll moves in
};

} // namespace lve
