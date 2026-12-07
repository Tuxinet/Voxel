#include "mob_sim.hpp"

#include <cstdlib>
#include <memory>
#include <string_view>

// libs
#include <glm/gtc/constants.hpp>

// std
#include <algorithm>
#include <cmath>
#include <limits>

namespace lve {

namespace {
constexpr float GRAVITY = 32.f;
constexpr float JUMP_SPEED = 8.5f;
constexpr float WALK_SPEED = 1.4f;
constexpr float FLEE_SPEED = 4.2f;
constexpr float SKIN = 1e-3f;
constexpr float STEP = 1.f / 60.f;
constexpr size_t MAX_BALLEFAR = 10;
constexpr size_t MAX_BOARS = 14;
constexpr size_t MAX_GARAGE_MOBS = 18;
constexpr float SPAWN_INTERVAL = 0.9f;
constexpr float DESPAWN_DISTANCE = 96.f;
constexpr float LIGHTER_DISTANCE = 6.f;
constexpr float LIGHTER_COOLDOWN = 12.f;
constexpr float CHASE_SPEED = 3.8f;
constexpr float ATTACK_REACH = 2.05f;
constexpr float ATTACK_COOLDOWN = 1.05f;
// Pogo-Dogo: bounces 0.75 blocks high (1.3 when it has to clear a block), squashing the spring
// on the ground for POGO_GROUND_TIME between bounces.
constexpr float POGO_BOUNCE_SPEED = 7.0f;
constexpr float POGO_HIGH_BOUNCE_SPEED = 9.2f;
constexpr float POGO_GROUND_TIME = 0.16f;
constexpr float POGO_HOP_SPEED = 2.6f;
// Now and then a big bounce with a frontflip (1.7 blocks up, one turn in the air).
constexpr float POGO_FLIP_SPEED = 10.5f;
constexpr float POGO_FLIP_AIRTIME = 2.f * POGO_FLIP_SPEED / GRAVITY;
constexpr float POGO_FLIP_CHANCE = 0.03f; // per bounce
constexpr float POGO_FLIP_COOLDOWN = 4.f;
constexpr float POGO_SPAWN_CHANCE = 0.35f; // per spawn tick while a city near a player has none

int blockIndex(float c) { return static_cast<int>(std::floor(c + 0.5f)); }
bool isSolid(BlockState s) { return blockProperties(s).solid; }
bool isOpaque(BlockState s) { return blockProperties(s).lightOpacity >= 15; }

float wrapAngle(float a) {
  a = std::fmod(a + glm::pi<float>(), glm::two_pi<float>());
  if (a < 0.f)
    a += glm::two_pi<float>();
  return a - glm::pi<float>();
}
} // namespace

float MobSim::random01(uint32_t &state) {
  state = state * 1664525u + 1013904223u;
  return static_cast<float>((state >> 8) & 0xFFFFu) / 65536.f;
}

float MobSim::brightness(ServerWorld &world, glm::ivec3 cell, float dl) const {
  bool openSky = true;
  for (int dy = 1; dy <= 64 && cell.y - dy >= 0; dy++) {
    if (isOpaque(world.getBlock(cell.x, cell.y - dy, cell.z))) {
      openSky = false;
      break;
    }
  }
  float light = openSky ? dl : 0.f;
  for (int dx = -8; dx <= 8; dx += 2) {
    for (int dy = -4; dy <= 4; dy += 2) {
      for (int dz = -8; dz <= 8; dz += 2) {
        const auto &bp = blockProperties(world.getBlock(cell.x + dx, cell.y + dy, cell.z + dz));
        if (bp.emissive) {
          const int dist = std::abs(dx) + std::abs(dy) + std::abs(dz);
          if (dist < 15)
            light = std::max(light, (15.f - dist) / 15.f);
        }
      }
    }
  }
  return light;
}

const char *MobSim::displayName(MobKind kind) {
  switch (kind) {
  case MobKind::WildBoar:
    return "Wild Boar";
  case MobKind::BallefarWelder:
    return "Sveise-Ballefar";
  case MobKind::BallefarMechanic:
    return "Garasje-Ballefar";
  case MobKind::Villager:
    return "Villager";
  case MobKind::PogoDogo:
    return "Pogo-Dogo";
  default:
    return "BALLEFAR";
  }
}

float MobSim::lighterRaise(const Mob &mob) const {
  if (mob.deathTimer >= 0.f)
    return 0.f;
  if (mob.kind == MobKind::BallefarMechanic) {
    // 0 = relaxed, 0.35 = aggro guard, up to 1.0 during wrench swing.
    const float base = mob.aggroTimer > 0.f ? 0.35f : 0.f;
    return std::clamp(base + mob.swingAnim * 0.65f, 0.f, 1.f);
  }
  if ((mob.kind != MobKind::Ballefar && mob.kind != MobKind::BallefarWelder) || mob.lighterTime < 0.f)
    return 0.f;
  constexpr float FADE = 0.45f;
  const float up = std::clamp(mob.lighterTime / FADE, 0.f, 1.f);
  const float down = std::clamp((mob.lighterDuration - mob.lighterTime) / FADE, 0.f, 1.f);
  const float t = std::min(up, down);
  return t * t * (3.f - 2.f * t);
}

void MobSim::spawnAt(MobKind kind, glm::vec3 feet, float yaw) {
  Mob m{};
  m.id = nextId++;
  m.kind = kind;
  m.feet = feet;
  m.yaw = yaw;
  m.targetYaw = yaw;
  switch (kind) {
  case MobKind::WildBoar:
    m.health = 8.f;
    break;
  case MobKind::BallefarWelder:
    m.health = 14.f;
    break;
  case MobKind::BallefarMechanic:
    m.health = 16.f;
    break;
  case MobKind::PogoDogo:
    m.health = 8.f;
    break;
  default:
    m.health = 10.f;
    break;
  }
  m.stateTimer = 2.f + random01(spawnRng) * 3.f;
  m.rng = spawnRng ^ (m.id * 2654435761u);
  mobs.push_back(m);
}

// VOXEL_DISABLE_BALLEFAR=1 (or DISABLE_BALLEFAR=1) at launch: no Ballefar (any variant) spawns
// naturally, in the overworld or the garage. Wild boars still spawn.
static bool ballefarSpawningDisabled() {
  static const bool disabled = [] {
    for (const char *name : {"VOXEL_DISABLE_BALLEFAR", "DISABLE_BALLEFAR"})
      if (const char *v = std::getenv(name); v && *v && std::string_view{v} != "0")
        return true;
    return false;
  }();
  return disabled;
}

void MobSim::trySpawn(ServerWorld &world, const std::vector<MobPlayerTarget> &players, float dl) {
  if (players.empty())
    return;
  const bool noBallefar = ballefarSpawningDisabled();

  const glm::vec3 anchor = players[static_cast<size_t>(random01(spawnRng) * players.size()) % players.size()].feet;

  // Ballefars Garasje: exclusively spawns Ballefar variants across all 3 concrete levels!
  if (world.getDimension() == Dimension::BallefarGarage) {
    if (noBallefar || mobs.size() >= MAX_GARAGE_MOBS)
      return;
    size_t classicCount = 0, welderCount = 0, mechCount = 0;
    for (const auto &m : mobs) {
      if (m.kind == MobKind::Ballefar)
        classicCount++;
      else if (m.kind == MobKind::BallefarWelder)
        welderCount++;
      else if (m.kind == MobKind::BallefarMechanic)
        mechCount++;
    }
    MobKind chosen = MobKind::Ballefar;
    if (welderCount <= mechCount && welderCount <= classicCount)
      chosen = MobKind::BallefarWelder;
    else if (mechCount <= classicCount)
      chosen = MobKind::BallefarMechanic;

    for (int attempt = 0; attempt < 6; attempt++) {
      const float angle = random01(spawnRng) * glm::two_pi<float>();
      const float radius = 12.f + random01(spawnRng) * 26.f;
      const int x = static_cast<int>(std::round(anchor.x + std::cos(angle) * radius));
      const int z = static_cast<int>(std::round(anchor.z + std::sin(angle) * radius));
      const int baseY = std::clamp(static_cast<int>(std::round(anchor.y)) +
                                       static_cast<int>((random01(spawnRng) - 0.5f) * 18.f),
                                   130, 180);
      for (int dy = -6; dy <= 6; dy++) {
        const int y = baseY + dy;
        const BlockState fl = world.getBlock(x, y, z);
        if (!isSolid(fl) || fl == BlockState::BEDROCK)
          continue;
        if (isSolid(world.getBlock(x, y - 1, z)) || isSolid(world.getBlock(x, y - 2, z)))
          continue;
        if (isLiquid(world.getBlock(x, y - 1, z)) || world.getBlock(x, y - 1, z) == BlockState::GARAGE_PORTAL)
          continue;
        const glm::vec3 feet{static_cast<float>(x), y - 0.5f - SKIN, static_cast<float>(z)};
        if (collides(world, chosen, feet))
          continue;
        spawnAt(chosen, feet, random01(spawnRng) * glm::two_pi<float>());
        return;
      }
    }
    return;
  }

  if (trySpawnPogoDogo(world, anchor, players))
    return;

  size_t ballefarCount = 0, boarCount = 0;
  for (const auto &m : mobs) {
    if (m.kind == MobKind::Ballefar)
      ballefarCount++;
    else if (m.kind == MobKind::WildBoar)
      boarCount++;
  }

  // Try spawning a WildBoar on surface grass during the day.
  if (boarCount < MAX_BOARS && dl > 0.35f) {
    const float angle = random01(spawnRng) * glm::two_pi<float>();
    const float radius = 18.f + random01(spawnRng) * 28.f;
    const int x = static_cast<int>(std::round(anchor.x + std::cos(angle) * radius));
    const int z = static_cast<int>(std::round(anchor.z + std::sin(angle) * radius));
    const int y = world.surfaceY(x, z);
    const BlockState floor = world.getBlock(x, y, z);
    if ((floor == BlockState::GRASS || floor == BlockState::SNOWY_GRASS) && y > 3) {
      const glm::vec3 feet{static_cast<float>(x), y - 0.5f - SKIN, static_cast<float>(z)};
      if (!collides(world, MobKind::WildBoar, feet)) {
        spawnAt(MobKind::WildBoar, feet, random01(spawnRng) * glm::two_pi<float>());
        return;
      }
    }
  }

  // Try spawning a BALLEFAR underground in the darkest of up to 4 candidates.
  if (!noBallefar && ballefarCount < MAX_BALLEFAR) {
    bool found = false;
    float bestBright = 2.f;
    glm::vec3 bestFeet{0.f};
    for (int attempt = 0; attempt < 4; attempt++) {
      const float angle = random01(spawnRng) * glm::two_pi<float>();
      const float radius = 14.f + random01(spawnRng) * 26.f;
      const int x = static_cast<int>(std::round(anchor.x + std::cos(angle) * radius));
      const int z = static_cast<int>(std::round(anchor.z + std::sin(angle) * radius));
      const int baseY = std::clamp(static_cast<int>(std::round(anchor.y)) + static_cast<int>((random01(spawnRng) - 0.5f) * 24.f),
                                   10, CHUNK_SIZE_Y - 10);
      for (int dy = -6; dy <= 6; dy++) {
        const int y = baseY + dy;
        if (!isSolid(world.getBlock(x, y, z)))
          continue;
        if (isSolid(world.getBlock(x, y - 1, z)) || isSolid(world.getBlock(x, y - 2, z)))
          continue;
        if (isLiquid(world.getBlock(x, y - 1, z)))
          continue;
        // Must be underground (something opaque above within 64 blocks).
        bool underground = false;
        for (int up = 3; up <= 64 && y - up >= 0; up++) {
          if (isOpaque(world.getBlock(x, y - up, z))) {
            underground = true;
            break;
          }
        }
        if (!underground)
          continue;
        // Keep Ballefar out of city subway tunnels & basements (cave clearance = 40 blocks).
        const ColumnInfo col = world.getGenerator().describeColumn(x, z);
        if (col.shape.settled == 2 && static_cast<float>(CHUNK_SIZE_Y - y) > col.shape.baseHeight - 40.f)
          continue;
        const glm::vec3 feet{static_cast<float>(x), y - 0.5f - SKIN, static_cast<float>(z)};
        if (collides(world, MobKind::Ballefar, feet))
          continue;
        const float br = brightness(world, {x, y - 1, z}, dl);
        if (br < bestBright) {
          bestBright = br;
          bestFeet = feet;
          found = true;
        }
        break;
      }
    }
    if (found)
      spawnAt(MobKind::Ballefar, bestFeet, random01(spawnRng) * glm::two_pi<float>());
  }
}

bool MobSim::trySpawnPogoDogo(ServerWorld &world, glm::vec3 anchor, const std::vector<MobPlayerTarget> &players) {
  if (world.getDimension() != Dimension::Overworld || random01(spawnRng) >= POGO_SPAWN_CHANCE)
    return false;
  const int ax = static_cast<int>(std::round(anchor.x)), az = static_cast<int>(std::round(anchor.z));
  std::vector<std::shared_ptr<const Settlement>> near;
  world.getGenerator().settlements().overlapping({ax - 48, az - 48, ax + 48, az + 48}, near);
  for (const auto &s : near) {
    if (s->kind != SettlementKind::City || !s->core.contains(ax, az))
      continue;
    const uint64_t key = (static_cast<uint64_t>(static_cast<uint32_t>(s->centre.x)) << 32) |
                         static_cast<uint32_t>(s->centre.y);
    const bool taken = std::any_of(mobs.begin(), mobs.end(), [&](const Mob &m) {
      return m.kind == MobKind::PogoDogo && m.cityKey == key;
    });
    if (taken)
      continue;

    // A random spot on a street 14..44 blocks from the player (inside the street grid).
    std::vector<const Road *> roads;
    s->forRoadsNear(ax, az, 44, [&](const Road &r) { roads.push_back(&r); });
    for (int attempt = 0; attempt < 6 && !roads.empty(); attempt++) {
      const Road &road = *roads[static_cast<size_t>(random01(spawnRng) * roads.size()) % roads.size()];
      const float t = random01(spawnRng);
      const float across = (random01(spawnRng) * 2.f - 1.f) * static_cast<float>(road.halfWidth);
      const bool alongX = road.a.y == road.b.y;
      const glm::vec2 a{road.a}, b{road.b};
      glm::vec2 p = a + (b - a) * t;
      if (alongX)
        p.y += across;
      else
        p.x += across;
      const int x = static_cast<int>(std::round(p.x)), z = static_cast<int>(std::round(p.y));
      const float d = glm::length(glm::vec2(static_cast<float>(x) - anchor.x, static_cast<float>(z) - anchor.z));
      if (d < 14.f || d > 44.f || !s->core.contains(x, z))
        continue;
      bool tooClose = false;
      for (const auto &pl : players)
        tooClose |= glm::length(glm::vec2(pl.feet.x - x, pl.feet.z - z)) < 10.f;
      if (tooClose)
        continue;
      // Street level: the road surface block sits at height s->level (world y counts downward).
      const int floorY = CHUNK_SIZE_Y - s->level;
      for (int dy = 0; dy >= -2; dy--) {
        const int y = floorY + dy;
        if (!isSolid(world.getBlock(x, y, z)) || isLiquid(world.getBlock(x, y - 1, z)))
          continue;
        const glm::vec3 feet{static_cast<float>(x), y - 0.5f - SKIN, static_cast<float>(z)};
        if (collides(world, MobKind::PogoDogo, feet))
          continue;
        spawnAt(MobKind::PogoDogo, feet, random01(spawnRng) * glm::two_pi<float>());
        mobs.back().cityKey = key;
        mobs.back().cityCore = s->core;
        return true;
      }
    }
  }
  return false;
}

void MobSim::thinkPogoDogo(Mob &mob, float dt, ServerWorld &world) {
  mob.flipCooldown = std::max(0.f, mob.flipCooldown - dt);
  mob.headYaw *= std::exp(-6.f * dt);
  if (mob.fleeTimer > 0.f) {
    mob.fleeTimer = std::max(0.f, mob.fleeTimer - dt);
    mob.wish = glm::vec2{std::sin(mob.targetYaw), std::cos(mob.targetYaw)} * (POGO_HOP_SPEED * 1.6f);
    return;
  }

  mob.stateTimer -= dt;
  if (mob.stateTimer <= 0.f) {
    if (glm::dot(mob.wish, mob.wish) > 0.01f && random01(mob.rng) < 0.3f) {
      mob.wish = {0.f, 0.f}; // bounce on the spot for a bit
      mob.stateTimer = 1.f + random01(mob.rng) * 2.f;
    } else {
      mob.targetYaw = random01(mob.rng) * glm::two_pi<float>();
      mob.wish = glm::vec2{std::sin(mob.targetYaw), std::cos(mob.targetYaw)} * POGO_HOP_SPEED;
      mob.stateTimer = 2.f + random01(mob.rng) * 4.f;
    }
  }

  // Stay in the city's street grid: head back towards the middle when near its edge.
  const IRect inner = mob.cityCore.grown(-6);
  if (mob.cityKey != 0 && !inner.contains(blockIndex(mob.feet.x), blockIndex(mob.feet.z))) {
    const glm::vec2 mid{(mob.cityCore.x0 + mob.cityCore.x1) * 0.5f, (mob.cityCore.z0 + mob.cityCore.z1) * 0.5f};
    const glm::vec2 dir = glm::normalize(mid - glm::vec2(mob.feet.x, mob.feet.z) + glm::vec2(1e-3f));
    mob.targetYaw = std::atan2(dir.x, dir.y);
    mob.wish = dir * POGO_HOP_SPEED;
    mob.stateTimer = std::max(mob.stateTimer, 2.f);
  }

  // Don't bounce off drops > 3 blocks or into water.
  if (mob.onGround && glm::dot(mob.wish, mob.wish) > 0.01f) {
    const glm::vec2 dir = glm::normalize(mob.wish);
    const int aheadX = blockIndex(mob.feet.x + dir.x * 1.2f);
    const int aheadZ = blockIndex(mob.feet.z + dir.y * 1.2f);
    const int baseY = blockIndex(mob.feet.y + 0.1f);
    bool safeFloor = false;
    for (int dy = -1; dy <= 3; dy++) {
      const BlockState b = world.getBlock(aheadX, baseY + dy, aheadZ);
      if (isLiquid(b))
        break;
      if (isSolid(b)) {
        safeFloor = true;
        break;
      }
    }
    if (!safeFloor) {
      mob.targetYaw = wrapAngle(mob.targetYaw + glm::pi<float>() * 0.75f);
      mob.wish = glm::vec2{std::sin(mob.targetYaw), std::cos(mob.targetYaw)} * POGO_HOP_SPEED;
    }
  }
}

void MobSim::think(Mob &mob, float dt, ServerWorld &world, const std::vector<MobPlayerTarget> &players,
                   std::vector<MobAttackEvent> *attacksOut) {
  mob.hurtTimer = std::max(0.f, mob.hurtTimer - dt);
  mob.lighterCooldown = std::max(0.f, mob.lighterCooldown - dt);
  mob.attackCooldown = std::max(0.f, mob.attackCooldown - dt);
  mob.swingAnim = std::max(0.f, mob.swingAnim - dt * 3.5f);
  if (mob.aggroTimer > 0.f) {
    mob.aggroTimer = std::max(0.f, mob.aggroTimer - dt);
    if (mob.aggroTimer <= 0.f)
      mob.aggroPlayerId = 0;
  }

  if (mob.deathTimer >= 0.f) {
    mob.deathTimer += dt;
    mob.wish = {0.f, 0.f};
    return;
  }

  if (mob.kind == MobKind::PogoDogo) {
    thinkPogoDogo(mob, dt, world);
    return;
  }

  // Nearest player + aggro target lookup.
  float nearestDistSq = std::numeric_limits<float>::infinity();
  glm::vec3 nearestPlayer{0.f};
  const MobPlayerTarget *aggroTarget = nullptr;
  for (const auto &p : players) {
    const glm::vec3 d = p.feet - mob.feet;
    const float d2 = glm::dot(d, d);
    if (d2 < nearestDistSq) {
      nearestDistSq = d2;
      nearestPlayer = p.feet;
    }
    if (mob.aggroPlayerId != 0 && p.playerId == mob.aggroPlayerId && !p.creative)
      aggroTarget = &p;
  }

  // Provoked Garasje-Ballefar chases attacker and bonks with wrench!
  if (mob.kind == MobKind::BallefarMechanic && mob.aggroTimer > 0.f) {
    if (!aggroTarget) {
      mob.aggroTimer = 0.f;
      mob.aggroPlayerId = 0;
    } else {
      const glm::vec3 diff = aggroTarget->feet - mob.feet;
      const glm::vec2 horiz{diff.x, diff.z};
      const float hDist = glm::length(horiz);
      const float dist3 = glm::length(diff);
      if (dist3 > 28.f) {
        mob.aggroTimer = 0.f;
        mob.aggroPlayerId = 0;
      } else {
        if (hDist > 1e-3f) {
          mob.targetYaw = std::atan2(horiz.x, horiz.y);
          mob.headYaw = std::clamp(wrapAngle(mob.targetYaw - mob.yaw), -0.6f, 0.6f);
        }
        if (hDist > 1.25f) {
          const glm::vec2 dir = horiz / std::max(hDist, 1e-4f);
          mob.wish = dir * CHASE_SPEED;
        } else {
          mob.wish = {0.f, 0.f};
        }
        if (dist3 <= ATTACK_REACH && mob.attackCooldown <= 0.f) {
          mob.attackCooldown = ATTACK_COOLDOWN;
          mob.swingAnim = 1.f;
          if (attacksOut) {
            const glm::vec2 kdir = hDist > 1e-3f ? (horiz / hDist) : glm::vec2{1.f, 0.f};
            attacksOut->push_back(MobAttackEvent{aggroTarget->playerId, 4.f,
                                                 glm::vec3{kdir.x * 7.5f, -4.2f, kdir.y * 7.5f},
                                                 MobKind::BallefarMechanic});
          }
        }
        return;
      }
    }
  }

  // BALLEFAR lighter interaction when a player is within 6 blocks.
  if (mob.kind == MobKind::Ballefar && mob.fleeTimer <= 0.f) {
    if (mob.lighterTime >= 0.f) {
      mob.lighterTime += dt;
      mob.wish = {0.f, 0.f};
      const glm::vec2 toP{nearestPlayer.x - mob.feet.x, nearestPlayer.z - mob.feet.z};
      if (glm::dot(toP, toP) > 1e-4f) {
        mob.targetYaw = std::atan2(toP.x, toP.y);
        mob.headYaw = std::clamp(wrapAngle(mob.targetYaw - mob.yaw), -0.8f, 0.8f);
      }
      if (mob.lighterTime >= mob.lighterDuration) {
        mob.lighterTime = -1.f;
        mob.lighterCooldown = LIGHTER_COOLDOWN;
        mob.headYaw = 0.f;
      }
      return;
    }
    if (mob.lighterCooldown <= 0.f && nearestDistSq <= LIGHTER_DISTANCE * LIGHTER_DISTANCE) {
      mob.lighterTime = 0.f;
      mob.lighterDuration = 10.f + random01(mob.rng) * 2.f;
      mob.wish = {0.f, 0.f};
      return;
    }
  }

  // Sveise-Ballefar: periodically stops to weld with crackling blue arc bursts!
  if (mob.kind == MobKind::BallefarWelder && mob.fleeTimer <= 0.f) {
    if (mob.lighterTime >= 0.f) {
      mob.lighterTime += dt;
      mob.wish = {0.f, 0.f};
      if (mob.lighterTime >= mob.lighterDuration) {
        mob.lighterTime = -1.f;
        mob.lighterCooldown = 5.f + random01(mob.rng) * 6.f;
      }
      return;
    }
    if (mob.lighterCooldown <= 0.f && nearestDistSq <= 28.f * 28.f && random01(mob.rng) < dt * 0.45f) {
      mob.lighterTime = 0.f;
      mob.lighterDuration = 4.5f + random01(mob.rng) * 3.5f;
      mob.wish = {0.f, 0.f};
      return;
    }
  }
  mob.headYaw *= std::exp(-6.f * dt);

  if (mob.fleeTimer > 0.f) {
    mob.fleeTimer = std::max(0.f, mob.fleeTimer - dt);
    const glm::vec2 dir{std::sin(mob.targetYaw), std::cos(mob.targetYaw)};
    mob.wish = dir * FLEE_SPEED;
    return;
  }

  mob.stateTimer -= dt;
  if (mob.stateTimer <= 0.f) {
    // Garasje-Ballefar loves pausing deadpan in front of a nearby Washing Machine.
    if (mob.kind == MobKind::BallefarMechanic && random01(mob.rng) < 0.45f) {
      const glm::ivec3 c{blockIndex(mob.feet.x), blockIndex(mob.feet.y - 0.5f), blockIndex(mob.feet.z)};
      for (int dx = -4; dx <= 4; dx++) {
        for (int dz = -4; dz <= 4; dz++) {
          if (world.getBlock(c.x + dx, c.y, c.z + dz) == BlockState::WASHING_MACHINE) {
            mob.targetYaw = std::atan2(static_cast<float>(dx), static_cast<float>(dz));
            mob.wish = {0.f, 0.f};
            mob.stateTimer = 4.f + random01(mob.rng) * 4.f;
            return;
          }
        }
      }
    }
    if (glm::dot(mob.wish, mob.wish) > 0.01f && random01(mob.rng) < 0.45f) {
      mob.wish = {0.f, 0.f};
      mob.stateTimer = 1.5f + random01(mob.rng) * 3.f;
    } else {
      float chosenYaw = random01(mob.rng) * glm::two_pi<float>();
      if (mob.kind == MobKind::Ballefar) {
        // Prefer the darkest of 8 directions 5 blocks out.
        float bestB = 2.f;
        for (int i = 0; i < 8; i++) {
          const float a = i * (glm::two_pi<float>() / 8.f);
          const glm::ivec3 probe{blockIndex(mob.feet.x + std::sin(a) * 5.f), blockIndex(mob.feet.y - 1.f),
                                 blockIndex(mob.feet.z + std::cos(a) * 5.f)};
          const float b = brightness(world, probe, daylight) + random01(mob.rng) * 0.08f;
          if (b < bestB) {
            bestB = b;
            chosenYaw = a;
          }
        }
      }
      mob.targetYaw = chosenYaw;
      mob.wish = glm::vec2{std::sin(chosenYaw), std::cos(chosenYaw)} * WALK_SPEED;
      mob.stateTimer = 2.f + random01(mob.rng) * 5.f;
    }
  }

  // Avoid walking off drops > 3 blocks when wandering calmly.
  if (mob.onGround && glm::dot(mob.wish, mob.wish) > 0.01f) {
    const glm::vec2 dir = glm::normalize(mob.wish);
    const int aheadX = blockIndex(mob.feet.x + dir.x * 0.8f);
    const int aheadZ = blockIndex(mob.feet.z + dir.y * 0.8f);
    const int baseY = blockIndex(mob.feet.y + 0.1f);
    bool safeFloor = false;
    for (int dy = 0; dy <= 3; dy++) {
      const BlockState b = world.getBlock(aheadX, baseY + dy, aheadZ);
      if (isSolid(b)) {
        safeFloor = true;
        break;
      }
    }
    if (!safeFloor) {
      mob.targetYaw = wrapAngle(mob.targetYaw + glm::pi<float>() * 0.75f);
      mob.wish = glm::vec2{std::sin(mob.targetYaw), std::cos(mob.targetYaw)} * WALK_SPEED;
    }
  }
}

void MobSim::physics(Mob &mob, float dt, ServerWorld &world) {
  const float turnDiff = wrapAngle(mob.targetYaw - mob.yaw);
  mob.yaw = wrapAngle(mob.yaw + turnDiff * std::min(1.f, 8.f * dt));

  const float h = std::min(dt, STEP);

  // Pogo-Dogo: every landing squashes the spring for POGO_GROUND_TIME, then it bounces off again
  // (higher when a block is in the way). It steers in the air, the stick stays planted on the ground.
  const bool pogo = mob.kind == MobKind::PogoDogo && mob.deathTimer < 0.f;
  if (pogo) {
    if (mob.onGround) {
      mob.flipTime = -1.f; // landed
      mob.pogoGround += dt;
      mob.pogoSquash = std::sin(glm::pi<float>() * std::min(mob.pogoGround / POGO_GROUND_TIME, 1.f));
      mob.velocity.x *= std::exp(-18.f * h);
      mob.velocity.z *= std::exp(-18.f * h);
      if (mob.pogoGround >= POGO_GROUND_TIME) {
        // A block right ahead (where it wants to go): bounce high enough to clear it.
        bool wallAhead = false;
        if (glm::dot(mob.wish, mob.wish) > 0.01f) {
          const glm::vec2 dir = glm::normalize(mob.wish);
          wallAhead = collides(world, mob.kind, mob.feet + glm::vec3{dir.x * 0.5f, 0.f, dir.y * 0.5f});
        }
        mob.velocity.y = -(wallAhead ? POGO_HIGH_BOUNCE_SPEED : POGO_BOUNCE_SPEED);
        // Showing off: a frontflip, when there's headroom for the big bounce.
        if (!wallAhead && mob.flipCooldown <= 0.f && random01(mob.rng) < POGO_FLIP_CHANCE &&
            !collides(world, mob.kind, mob.feet - glm::vec3{0.f, 1.9f, 0.f})) {
          mob.velocity.y = -POGO_FLIP_SPEED;
          mob.flipTime = 0.f;
          mob.flipCooldown = POGO_FLIP_COOLDOWN;
        }
        mob.velocity.x = mob.wish.x;
        mob.velocity.z = mob.wish.y;
        mob.onGround = false;
        mob.pogoGround = 0.f;
        mob.pogoSquash = 0.f;
      }
    } else {
      mob.pogoGround = 0.f;
      mob.pogoSquash = 0.f;
      if (mob.flipTime >= 0.f)
        mob.flipTime += dt;
    }
    // Leans into the hop in the air, pushes forward a bit more while squashing.
    const float horiz = std::hypot(mob.onGround ? mob.wish.x : mob.velocity.x, mob.onGround ? mob.wish.y : mob.velocity.z);
    const float targetLean = std::clamp(horiz * 0.07f, 0.f, 0.3f) * (mob.onGround ? 0.6f + 0.6f * mob.pogoSquash : 1.f);
    mob.lean += (targetLean - mob.lean) * (1.f - std::exp(-10.f * dt));
  }

  const float accel = pogo ? (mob.onGround ? 0.f : 3.f) : (mob.onGround ? 14.f : 4.f);
  const float blend = 1.f - std::exp(-accel * h);
  mob.velocity.x += (mob.wish.x - mob.velocity.x) * blend;
  mob.velocity.z += (mob.wish.y - mob.velocity.z) * blend;

  const bool inWater =
      isWater(world.getBlock(blockIndex(mob.feet.x), blockIndex(mob.feet.y - 0.4f), blockIndex(mob.feet.z)));
  if (inWater) {
    mob.velocity.y = std::min(mob.velocity.y + 4.f * h, 2.f);
    mob.velocity.y = std::min(mob.velocity.y, -2.5f); // bob up in water
  } else if (mob.onGround && mob.velocity.y >= 0.f) {
    mob.velocity.y = 0.f;
  } else {
    mob.velocity.y = std::min(mob.velocity.y + GRAVITY * h, 60.f);
  }

  mob.blocked = false;
  if (moveAxis(world, mob, 0, mob.velocity.x * h)) {
    mob.velocity.x = 0.f;
    mob.blocked = true;
  }
  if (moveAxis(world, mob, 2, mob.velocity.z * h)) {
    mob.velocity.z = 0.f;
    mob.blocked = true;
  }

  // Hop single blocks when blocked horizontally.
  if (!pogo && mob.blocked && mob.onGround && glm::dot(mob.wish, mob.wish) > 0.01f) {
    mob.velocity.y = -JUMP_SPEED;
    mob.onGround = false;
  }

  const float dy = mob.velocity.y * h;
  if (moveAxis(world, mob, 1, dy)) {
    mob.onGround = dy > 0.f;
    mob.velocity.y = 0.f;
  } else {
    mob.onGround =
        mob.velocity.y >= 0.f && collides(world, mob.kind, mob.feet + glm::vec3{0.f, 2.f * SKIN, 0.f});
    if (mob.onGround)
      mob.velocity.y = 0.f;
  }

  const float horizSpeed = std::hypot(mob.velocity.x, mob.velocity.z);
  if (pogo)
    mob.walkPhase += dt * (mob.onGround ? 2.f : 9.f); // ears and tail flap while airborne
  else if (horizSpeed > 0.1f && mob.deathTimer < 0.f)
    mob.walkPhase += horizSpeed * h * 3.5f;
}

bool MobSim::collides(ServerWorld &world, MobKind kind, glm::vec3 p) const {
  const float halfW = widthOf(kind) * 0.5f;
  const float height = heightOf(kind);
  constexpr float eps = 1e-4f;
  const int x0 = blockIndex(p.x - halfW), x1 = blockIndex(p.x + halfW - eps);
  const int z0 = blockIndex(p.z - halfW), z1 = blockIndex(p.z + halfW - eps);
  const int y0 = blockIndex(p.y - height), y1 = blockIndex(p.y - eps);
  for (int x = x0; x <= x1; x++)
    for (int y = y0; y <= y1; y++)
      for (int z = z0; z <= z1; z++)
        if (isSolid(world.getBlock(x, y, z)))
          return true;
  return false;
}

bool MobSim::moveAxis(ServerWorld &world, Mob &mob, int axis, float delta) {
  if (delta == 0.f)
    return false;
  const float prev = mob.feet[axis];
  mob.feet[axis] += delta;
  if (!collides(world, mob.kind, mob.feet))
    return false;

  const float halfW = widthOf(mob.kind) * 0.5f;
  const float height = heightOf(mob.kind);
  if (axis == 1) {
    if (delta > 0.f)
      mob.feet.y = blockIndex(mob.feet.y) - 0.5f - SKIN;
    else
      mob.feet.y = blockIndex(mob.feet.y - height) + 0.5f + SKIN + height;
  } else if (delta > 0.f) {
    mob.feet[axis] = blockIndex(mob.feet[axis] + halfW) - 0.5f - SKIN - halfW;
  } else {
    mob.feet[axis] = blockIndex(mob.feet[axis] - halfW) + 0.5f + SKIN + halfW;
  }
  if (collides(world, mob.kind, mob.feet))
    mob.feet[axis] = prev;
  return true;
}

void MobSim::update(float dt, ServerWorld &world, const std::vector<MobPlayerTarget> &players, float daylightNow,
                    std::vector<MobAttackEvent> *attacksOut) {
  daylight = daylightNow;
  dt = std::min(dt, 0.1f);

  spawnTimer += dt;
  if (spawnTimer >= SPAWN_INTERVAL) {
    spawnTimer = 0.f;
    trySpawn(world, players, daylightNow);
  }

  for (auto &m : mobs) {
    think(m, dt, world, players, attacksOut);
    physics(m, dt, world);
  }

  // Despawn finished deaths or mobs > DESPAWN_DISTANCE from all players.
  const float despawnSq = DESPAWN_DISTANCE * DESPAWN_DISTANCE;
  mobs.erase(std::remove_if(mobs.begin(), mobs.end(),
                            [&](const Mob &m) {
                              if (m.deathTimer >= 0.8f)
                                return true;
                              if (players.empty())
                                return false;
                              for (const auto &p : players) {
                                const glm::vec3 d = m.feet - p.feet;
                                if (glm::dot(d, d) <= despawnSq)
                                  return false;
                              }
                              return true;
                            }),
             mobs.end());
}

void MobSim::update(float dt, ServerWorld &world, const std::vector<glm::vec3> &playerPositions, float daylightNow) {
  std::vector<MobPlayerTarget> targets;
  targets.reserve(playerPositions.size());
  for (size_t i = 0; i < playerPositions.size(); i++)
    targets.push_back(MobPlayerTarget{static_cast<uint32_t>(i + 1), playerPositions[i], false});
  update(dt, world, targets, daylightNow, nullptr);
}

std::optional<std::pair<uint32_t, float>> MobSim::raycast(glm::vec3 origin, glm::vec3 direction,
                                                          float maxDistance) const {
  direction = glm::normalize(direction);
  std::optional<std::pair<uint32_t, float>> best;
  for (const auto &m : mobs) {
    if (m.deathTimer >= 0.f)
      continue;
    const float hw = widthOf(m.kind) * 0.55f;
    const glm::vec3 lo{m.feet.x - hw, m.feet.y - heightOf(m.kind), m.feet.z - hw};
    const glm::vec3 hi{m.feet.x + hw, m.feet.y, m.feet.z + hw};
    float tmin = 0.f, tmax = maxDistance;
    bool hitBox = true;
    for (int a = 0; a < 3; a++) {
      if (std::abs(direction[a]) < 1e-6f) {
        if (origin[a] < lo[a] || origin[a] > hi[a]) {
          hitBox = false;
          break;
        }
      } else {
        float t1 = (lo[a] - origin[a]) / direction[a];
        float t2 = (hi[a] - origin[a]) / direction[a];
        if (t1 > t2)
          std::swap(t1, t2);
        tmin = std::max(tmin, t1);
        tmax = std::min(tmax, t2);
        if (tmin > tmax) {
          hitBox = false;
          break;
        }
      }
    }
    if (hitBox && (!best || tmin < best->second))
      best = {m.id, tmin};
  }
  return best;
}

bool MobSim::hit(uint32_t id, glm::vec3 from, float damage, std::vector<ItemStack> &dropsOut, glm::vec3 &deathPosOut,
                 uint32_t attackerPlayerId) {
  for (auto &m : mobs) {
    if (m.id != id || m.deathTimer >= 0.f)
      continue;
    m.health -= std::max(1.f, damage);
    m.hurtTimer = 0.35f;
    m.lighterTime = -1.f;

    glm::vec2 away{m.feet.x - from.x, m.feet.z - from.z};
    const float len = glm::length(away);
    away = len > 1e-4f ? (away / len) : glm::vec2{1.f, 0.f};
    m.velocity.x = away.x * 6.5f;
    m.velocity.z = away.y * 6.5f;
    m.velocity.y = -4.5f;
    m.onGround = false;

    if (m.kind == MobKind::BallefarMechanic && attackerPlayerId != 0) {
      // Garasje-Ballefar doesn't run — he gets mad and grabs his wrench!
      m.aggroPlayerId = attackerPlayerId;
      m.aggroTimer = 25.f;
      m.fleeTimer = 0.f;
      m.targetYaw = std::atan2(-away.x, -away.y);
    } else {
      m.targetYaw = std::atan2(away.x, away.y);
      m.fleeTimer = 6.f;
    }

    if (m.health <= 0.f) {
      m.deathTimer = 0.f;
      deathPosOut = m.feet - glm::vec3{0.f, heightOf(m.kind) * 0.5f, 0.f};
      if (m.kind == MobKind::WildBoar) {
        const uint16_t meat = static_cast<uint16_t>(1 + (static_cast<uint32_t>(random01(m.rng) * 3.f) % 3));
        dropsOut.push_back(ItemStack::make(ItemId::RAW_MEAT, meat));
        if (random01(m.rng) < 0.7f)
          dropsOut.push_back(ItemStack::make(ItemId::LEATHER, static_cast<uint16_t>(1 + (random01(m.rng) < 0.4f ? 1 : 0))));
      } else if (m.kind == MobKind::BallefarWelder) {
        dropsOut.push_back(ItemStack::make(ItemId::COPPER_INGOT, static_cast<uint16_t>(1 + (random01(m.rng) < 0.5f ? 1 : 0))));
        if (random01(m.rng) < 0.75f)
          dropsOut.push_back(ItemStack::make(ItemId::IRON_INGOT, 1));
        if (random01(m.rng) < 0.30f)
          dropsOut.push_back(ItemStack::make(ItemId::RED_LIGHTER, 1));
      } else if (m.kind == MobKind::PogoDogo) {
        if (random01(m.rng) < 0.6f)
          dropsOut.push_back(ItemStack::make(ItemId::IRON_INGOT, 1)); // the pogo stick's spring
        if (random01(m.rng) < 0.4f)
          dropsOut.push_back(ItemStack::make(ItemId::LEATHER, 1)); // its collar
      } else if (m.kind == MobKind::BallefarMechanic) {
        dropsOut.push_back(ItemStack::make(ItemId::IRON_INGOT, static_cast<uint16_t>(1 + (random01(m.rng) < 0.5f ? 1 : 0))));
        if (random01(m.rng) < 0.55f)
          dropsOut.push_back(ItemStack::make(ItemId::COAL, 2));
        if (random01(m.rng) < 0.35f)
          dropsOut.push_back(ItemStack::make(ItemId::GARAGE_WRENCH, 1));
      } else {
        dropsOut.push_back(ItemStack::make(ItemId::COAL, static_cast<uint16_t>(1 + (random01(m.rng) < 0.5f ? 1 : 0))));
        if (random01(m.rng) < 0.6f)
          dropsOut.push_back(ItemStack::make(ItemId::LEATHER, 1));
        if (random01(m.rng) < 0.4f)
          dropsOut.push_back(ItemStack::make(ItemId::TORCH, 2));
        if (random01(m.rng) < 0.22f)
          dropsOut.push_back(ItemStack::make(ItemId::RED_LIGHTER, 1));
      }
    }
    return true;
  }
  return false;
}

std::vector<MobSnapshot> MobSim::snapshots() const {
  std::vector<MobSnapshot> out;
  out.reserve(mobs.size());
  for (const auto &m : mobs) {
    MobSnapshot s{};
    s.id = m.id;
    s.kind = m.kind;
    s.feet = m.feet;
    s.yaw = m.yaw;
    s.headYaw = m.headYaw;
    s.walkPhase = m.walkPhase;
    s.hurtTimer = m.hurtTimer;
    s.deathTimer = m.deathTimer;
    s.lighterRaise = m.kind == MobKind::PogoDogo ? m.pogoSquash : lighterRaise(m);
    s.lean = m.lean;
    if (m.kind == MobKind::PogoDogo && m.flipTime >= 0.f && m.deathTimer < 0.f)
      s.pose = static_cast<uint8_t>(1.f + std::clamp(m.flipTime / POGO_FLIP_AIRTIME, 0.f, 1.f) * 254.f);
    s.health = m.health;
    out.push_back(s);
  }
  return out;
}

} // namespace lve
