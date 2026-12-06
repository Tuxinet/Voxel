#include "boat_sim.hpp"

// libs
#include <glm/gtc/constants.hpp>

// std
#include <algorithm>
#include <cmath>

namespace lve {

namespace {
constexpr float GRAVITY = 28.f;
constexpr float SKIN = 1e-3f;
constexpr float STEP = 1.f / 60.f;
constexpr float WATER_SPEED = 8.8f;
constexpr float LAND_SPEED = 2.0f;
constexpr float ICE_SPEED = 16.5f;
constexpr float TURN_RATE = 2.1f; // rad/s

int blockIdx(float c) { return static_cast<int>(std::floor(c + 0.5f)); }
bool isSolid(BlockState s) { return blockProperties(s).solid; }
} // namespace

uint32_t BoatSim::spawn(glm::vec3 pos, float yaw) {
  Boat b{};
  b.snap.id = nextId++;
  b.snap.pos = pos;
  b.snap.yaw = yaw;
  boats.push_back(b);
  return b.snap.id;
}

bool BoatSim::mount(uint32_t boatId, uint32_t playerId) {
  if (playerId == 0)
    return false;
  // Already riding something? Dismount first.
  dismount(playerId);
  for (auto &b : boats) {
    if (b.snap.id == boatId) {
      if (b.snap.riderPlayerId != 0 && b.snap.riderPlayerId != playerId)
        return false;
      b.snap.riderPlayerId = playerId;
      b.throttle = 0.f;
      b.steer = 0.f;
      return true;
    }
  }
  return false;
}

std::optional<glm::vec3> BoatSim::dismount(uint32_t playerId) {
  for (auto &b : boats) {
    if (b.snap.riderPlayerId == playerId) {
      b.snap.riderPlayerId = 0;
      b.throttle = 0.f;
      b.steer = 0.f;
      return b.snap.pos + glm::vec3{0.f, -0.55f, 0.f};
    }
  }
  return std::nullopt;
}

void BoatSim::setRiderInput(uint32_t playerId, float throttle, float steer) {
  for (auto &b : boats) {
    if (b.snap.riderPlayerId == playerId) {
      b.throttle = std::clamp(throttle, -1.f, 1.f);
      b.steer = std::clamp(steer, -1.f, 1.f);
      return;
    }
  }
}

const BoatSnapshot *BoatSim::boatForRider(uint32_t playerId) const {
  if (playerId == 0)
    return nullptr;
  for (const auto &b : boats) {
    if (b.snap.riderPlayerId == playerId)
      return &b.snap;
  }
  return nullptr;
}

std::optional<std::pair<uint32_t, float>> BoatSim::raycastSnapshots(const std::vector<BoatSnapshot> &snaps,
                                                                    glm::vec3 origin, glm::vec3 direction,
                                                                    float maxDistance) {
  direction = glm::normalize(direction);
  std::optional<std::pair<uint32_t, float>> best;
  const float hw = WIDTH * 0.55f;
  for (const auto &b : snaps) {
    const glm::vec3 lo{b.pos.x - hw, b.pos.y - HEIGHT - 0.1f, b.pos.z - hw};
    const glm::vec3 hi{b.pos.x + hw, b.pos.y + 0.1f, b.pos.z + hw};
    float tmin = 0.f, tmax = maxDistance;
    bool hit = true;
    for (int a = 0; a < 3; a++) {
      if (std::abs(direction[a]) < 1e-6f) {
        if (origin[a] < lo[a] || origin[a] > hi[a]) {
          hit = false;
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
          hit = false;
          break;
        }
      }
    }
    if (hit && (!best || tmin < best->second))
      best = {b.id, tmin};
  }
  return best;
}

std::optional<std::pair<uint32_t, float>> BoatSim::raycast(glm::vec3 origin, glm::vec3 direction,
                                                           float maxDistance) const {
  return raycastSnapshots(snapshots(), origin, direction, maxDistance);
}

bool BoatSim::hit(uint32_t boatId, bool instantBreak, glm::vec3 &posOut, uint32_t &ejectedRiderOut) {
  ejectedRiderOut = 0;
  for (auto it = boats.begin(); it != boats.end(); ++it) {
    if (it->snap.id != boatId)
      continue;
    it->snap.hurtTimer = 0.35f;
    it->hits++;
    if (instantBreak || it->hits >= 2) {
      posOut = it->snap.pos + glm::vec3{0.f, -0.3f, 0.f};
      ejectedRiderOut = it->snap.riderPlayerId;
      boats.erase(it);
      return true;
    }
    return false;
  }
  return false;
}

bool BoatSim::collides(ServerWorld &world, glm::vec3 p) const {
  const float hw = WIDTH * 0.45f;
  constexpr float eps = 1e-4f;
  const int x0 = blockIdx(p.x - hw), x1 = blockIdx(p.x + hw - eps);
  const int z0 = blockIdx(p.z - hw), z1 = blockIdx(p.z + hw - eps);
  const int y0 = blockIdx(p.y - HEIGHT), y1 = blockIdx(p.y - eps);
  for (int x = x0; x <= x1; x++)
    for (int y = y0; y <= y1; y++)
      for (int z = z0; z <= z1; z++)
        if (isSolid(world.getBlock(x, y, z)))
          return true;
  return false;
}

bool BoatSim::moveAxis(ServerWorld &world, Boat &b, int axis, float delta) {
  if (delta == 0.f)
    return false;
  const float prev = b.snap.pos[axis];
  b.snap.pos[axis] += delta;
  if (!collides(world, b.snap.pos))
    return false;

  const float hw = WIDTH * 0.45f;
  if (axis == 1) {
    if (delta > 0.f)
      b.snap.pos.y = blockIdx(b.snap.pos.y) - 0.5f - SKIN;
    else
      b.snap.pos.y = blockIdx(b.snap.pos.y - HEIGHT) + 0.5f + SKIN + HEIGHT;
  } else if (delta > 0.f) {
    b.snap.pos[axis] = blockIdx(b.snap.pos[axis] + hw) - 0.5f - SKIN - hw;
  } else {
    b.snap.pos[axis] = blockIdx(b.snap.pos[axis] - hw) + 0.5f + SKIN + hw;
  }
  if (collides(world, b.snap.pos))
    b.snap.pos[axis] = prev;
  return true;
}

void BoatSim::update(float dt, ServerWorld &world) {
  dt = std::min(dt, 0.1f);
  const float h = std::min(dt, STEP);

  for (auto &b : boats) {
    b.snap.hurtTimer = std::max(0.f, b.snap.hurtTimer - dt);

    // Detect water surface or ice beneath the hull.
    const int cx = blockIdx(b.snap.pos.x);
    const int cz = blockIdx(b.snap.pos.z);
    const int cy = blockIdx(b.snap.pos.y - 0.1f);
    const int belowY = blockIdx(b.snap.pos.y + 0.15f);

    bool inWater = false;
    float waterSurfaceY = b.snap.pos.y;
    for (int dy = -1; dy <= 1; dy++) {
      if (isWater(world.getBlock(cx, cy + dy, cz))) {
        int topW = cy + dy;
        while (topW > 0 && isWater(world.getBlock(cx, topW - 1, cz)))
          topW--;
        const BlockState topState = world.getBlock(cx, topW, cz);
        waterSurfaceY = static_cast<float>(topW) - 0.5f + blockProperties(topState).surfaceDrop + 0.16f;
        inWater = true;
        break;
      }
    }
    const bool onIce = !inWater && b.onGround && world.getBlock(cx, belowY, cz) == BlockState::ICE;

    // Steering (A turns left = -yaw in +Z forward / -Y up? Wait: forward = (sin(yaw), cos(yaw)),
    // right = (cos(yaw), -sin(yaw)), so increasing yaw rotates forward toward +X (right)!
    // Thus steer > 0 (D) increases yaw, steer < 0 (A) decreases yaw.)
    if (b.snap.riderPlayerId != 0) {
      const float targetYawVel = b.steer * TURN_RATE;
      b.yawVel += (targetYawVel - b.yawVel) * (1.f - std::exp(-10.f * h));
    } else {
      b.yawVel *= std::exp(-12.f * h);
    }
    b.snap.yaw = std::fmod(b.snap.yaw + b.yawVel * h, glm::two_pi<float>());
    if (b.snap.yaw < 0.f)
      b.snap.yaw += glm::two_pi<float>();

    // Forward rowing acceleration & surface-dependent drag.
    const glm::vec2 forward{std::sin(b.snap.yaw), std::cos(b.snap.yaw)};
    const float maxSpeed = inWater ? WATER_SPEED : (onIce ? ICE_SPEED : LAND_SPEED);
    const float drag = inWater ? 3.2f : (onIce ? 0.55f : 9.0f);
    const float accel = inWater ? 24.f : (onIce ? 12.f : 16.f);

    if (b.snap.riderPlayerId != 0 && std::abs(b.throttle) > 0.01f) {
      const float speedFactor = b.throttle > 0.f ? 1.f : 0.45f;
      const glm::vec2 targetV = forward * (b.throttle * maxSpeed * speedFactor);
      const float blend = 1.f - std::exp(-accel * h * 0.25f);
      b.vel.x += (targetV.x - b.vel.x) * blend;
      b.vel.z += (targetV.y - b.vel.z) * blend;
    } else {
      const float damp = std::exp(-drag * h);
      b.vel.x *= damp;
      b.vel.z *= damp;
    }

    // Animate oars when rowing or turning.
    const float oarActivity =
        (b.snap.riderPlayerId != 0) ? std::max(std::abs(b.throttle), std::abs(b.steer) * 0.7f) : 0.f;
    if (oarActivity > 0.05f)
      b.snap.paddlePhase += oarActivity * h * 6.5f;

    // Vertical buoyancy on water vs gravity on land.
    if (inWater) {
      const float diff = waterSurfaceY - b.snap.pos.y;
      b.vel.y += diff * 42.f * h;
      b.vel.y *= std::exp(-7.f * h);
      b.onGround = false;
    } else if (b.onGround && b.vel.y >= 0.f) {
      b.vel.y = 0.f;
    } else {
      b.vel.y = std::min(b.vel.y + GRAVITY * h, 50.f);
    }

    if (moveAxis(world, b, 0, b.vel.x * h))
      b.vel.x = 0.f;
    if (moveAxis(world, b, 2, b.vel.z * h))
      b.vel.z = 0.f;
    const float dy = b.vel.y * h;
    if (moveAxis(world, b, 1, dy)) {
      b.onGround = dy > 0.f;
      b.vel.y = 0.f;
    } else if (!inWater) {
      b.onGround = b.vel.y >= 0.f && collides(world, b.snap.pos + glm::vec3{0.f, 2.f * SKIN, 0.f});
      if (b.onGround)
        b.vel.y = 0.f;
    }
  }
}

std::vector<BoatSnapshot> BoatSim::snapshots() const {
  std::vector<BoatSnapshot> out;
  out.reserve(boats.size());
  for (const auto &b : boats)
    out.push_back(b.snap);
  return out;
}

void BoatSim::restoreFromSnapshots(const std::vector<BoatSnapshot> &saved) {
  boats.clear();
  nextId = 1;
  for (const auto &s : saved) {
    Boat b{};
    b.snap = s;
    b.snap.id = nextId++;
    b.snap.riderPlayerId = 0;
    boats.push_back(b);
  }
}

} // namespace lve
