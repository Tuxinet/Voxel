#include "mob_system.hpp"

#include "block_textures.hpp"
#include "lve_block.hpp"

// libs
#include <glm/gtc/matrix_transform.hpp>
#include <glm/gtc/packing.hpp>

// std
#include <algorithm>
#include <cmath>

namespace lve {

namespace {
constexpr float GRAVITY = 32.f;
constexpr float JUMP_SPEED = 8.5f;
constexpr float WALK_SPEED = 1.4f;
constexpr float FLEE_SPEED = 4.2f;
constexpr float SKIN = 1e-3f;
constexpr float STEP = 1.f / 120.f;
constexpr size_t MAX_MOBS = 12;
constexpr float SPAWN_INTERVAL = 0.75f;
constexpr float DESPAWN_DISTANCE = 96.f;

int blockIndex(float c) { return static_cast<int>(std::floor(c + 0.5f)); }
bool isSolid(BlockState s) { return blockProperties(s).solid; }
bool isOpaque(BlockState s) { return blockProperties(s).lightOpacity >= 15; }

// Faces in ChunkVertex::NORMALS order.
constexpr Face FACE_ORDER[6] = {Face::Top, Face::Bottom, Face::Left, Face::Right, Face::Nose, Face::Tail};

ChunkVertex packVertex(glm::vec3 p, uint32_t normal, glm::vec2 uv, glm::vec3 tint) {
  ChunkVertex v{};
  v.position[0] = glm::packHalf1x16(p.x);
  v.position[1] = glm::packHalf1x16(p.y);
  v.position[2] = glm::packHalf1x16(p.z);
  v.position[3] = glm::packHalf1x16(static_cast<float>(tex::SNOW)); // plain white tile, tinted
  v.normalUv = static_cast<uint8_t>(normal | (uv.x > 0.5f ? 8u : 0u) | (uv.y > 0.5f ? 16u : 0u));
  v.blockId = static_cast<uint8_t>(BlockState::ENTITY);
  v.ao = 3;
  v.light[0] = 255;
  for (int i = 0; i < 3; i++)
    v.tint[i] = static_cast<uint8_t>(std::clamp(tint[i] * 0.5f * 255.f + 0.5f, 0.f, 255.f));
  v.tint[3] = 128; // alpha 1 (stored / 2)
  return v;
}

// An axis-aligned box [lo, hi] (model space) as 12 triangles.
void appendBox(std::vector<ChunkVertex> &out, glm::vec3 lo, glm::vec3 hi, glm::vec3 tint) {
  for (uint32_t i = 0; i < 6; i++) {
    for (const auto &vert : Block::faceVertices(FACE_ORDER[i])) {
      const glm::vec3 p = lo + (vert.position + 0.5f) * (hi - lo);
      out.push_back(packVertex(p, i, vert.uv, tint));
    }
  }
}

// Linear colours.
constexpr glm::vec3 SKIN_COLOUR{0.72f, 0.42f, 0.30f};
constexpr glm::vec3 SHIRT{0.50f, 0.035f, 0.03f};
constexpr glm::vec3 SHIRT_STRIPE{0.08f, 0.02f, 0.02f};
constexpr glm::vec3 JEANS{0.045f, 0.08f, 0.22f};
constexpr glm::vec3 BOOTS{0.06f, 0.035f, 0.02f};
constexpr glm::vec3 BEARD{0.16f, 0.075f, 0.03f};
constexpr glm::vec3 EYES{0.01f, 0.01f, 0.01f};
constexpr glm::vec3 CAP{0.04f, 0.16f, 0.05f};

// Shapes relative to their pivots (+y is down, +z is the front).
void headBoxes(std::vector<ChunkVertex> &v, glm::vec3 o) {
  appendBox(v, o + glm::vec3{-0.225f, -0.45f, -0.225f}, o + glm::vec3{0.225f, 0.f, 0.225f}, SKIN_COLOUR);
  appendBox(v, o + glm::vec3{-0.23f, -0.2f, 0.12f}, o + glm::vec3{0.23f, 0.06f, 0.29f}, BEARD);       // beard
  appendBox(v, o + glm::vec3{-0.23f, -0.27f, 0.2f}, o + glm::vec3{0.23f, -0.2f, 0.245f}, BEARD);       // moustache
  appendBox(v, o + glm::vec3{-0.04f, -0.3f, 0.225f}, o + glm::vec3{0.04f, -0.2f, 0.27f}, SKIN_COLOUR); // nose
  appendBox(v, o + glm::vec3{-0.15f, -0.34f, 0.225f}, o + glm::vec3{-0.07f, -0.28f, 0.235f}, EYES);
  appendBox(v, o + glm::vec3{0.07f, -0.34f, 0.225f}, o + glm::vec3{0.15f, -0.28f, 0.235f}, EYES);
  appendBox(v, o + glm::vec3{-0.24f, -0.5f, -0.24f}, o + glm::vec3{0.24f, -0.39f, 0.24f}, CAP);
  appendBox(v, o + glm::vec3{-0.24f, -0.43f, 0.24f}, o + glm::vec3{0.24f, -0.39f, 0.4f}, CAP); // brim
}
void bodyBoxes(std::vector<ChunkVertex> &v, glm::vec3 o) {
  appendBox(v, o + glm::vec3{-0.26f, -0.65f, -0.13f}, o + glm::vec3{0.26f, 0.f, 0.13f}, SHIRT);
  appendBox(v, o + glm::vec3{-0.265f, -0.4f, -0.135f}, o + glm::vec3{0.265f, -0.35f, 0.135f}, SHIRT_STRIPE);
  appendBox(v, o + glm::vec3{-0.265f, -0.1f, -0.135f}, o + glm::vec3{0.265f, -0.04f, 0.135f}, BOOTS); // belt
}
void legBoxes(std::vector<ChunkVertex> &v, glm::vec3 o) {
  appendBox(v, o + glm::vec3{-0.125f, 0.f, -0.125f}, o + glm::vec3{0.125f, 0.58f, 0.125f}, JEANS);
  appendBox(v, o + glm::vec3{-0.13f, 0.58f, -0.13f}, o + glm::vec3{0.13f, 0.7f, 0.16f}, BOOTS);
}
void armBoxes(std::vector<ChunkVertex> &v, glm::vec3 o) {
  appendBox(v, o + glm::vec3{-0.1f, -0.05f, -0.1f}, o + glm::vec3{0.1f, 0.45f, 0.1f}, SHIRT);
  appendBox(v, o + glm::vec3{-0.09f, 0.45f, -0.09f}, o + glm::vec3{0.09f, 0.6f, 0.09f}, SKIN_COLOUR);
}
} // namespace

MobSystem::MobSystem(LveDevice &device, LveUploadQueue &uploadQueue) {
  // Pivots in model space (feet at the origin, -Y up).
  leftLegPivot = {-0.125f, -0.7f, 0.f};
  rightLegPivot = {0.125f, -0.7f, 0.f};
  leftArmPivot = {-0.36f, -1.3f, 0.f};
  rightArmPivot = {0.36f, -1.3f, 0.f};
  headPivot = {0.f, -1.35f, 0.f};

  UploadBatch batch;
  auto make = [&](auto build) {
    std::vector<ChunkVertex> v;
    build(v);
    return ChunkMesh::create(device, v, batch);
  };
  const glm::vec3 zero{0.f};
  head = make([&](auto &v) { headBoxes(v, zero); });
  body = make([&](auto &v) { bodyBoxes(v, {0.f, -0.7f, 0.f}); });
  leftLeg = make([&](auto &v) { legBoxes(v, zero); });
  rightLeg = make([&](auto &v) { legBoxes(v, zero); });
  leftArm = make([&](auto &v) { armBoxes(v, zero); });
  rightArm = make([&](auto &v) { armBoxes(v, zero); });
  restPose = make([&](auto &v) {
    headBoxes(v, headPivot);
    bodyBoxes(v, {0.f, -0.7f, 0.f});
    legBoxes(v, leftLegPivot);
    legBoxes(v, rightLegPivot);
    armBoxes(v, leftArmPivot);
    armBoxes(v, rightArmPivot);
  });
  uploadQueue.submit(std::move(batch)); // used from the next frame on (after the copies)
}

float MobSystem::random01(uint32_t &state) {
  state = state * 747796405u + 2891336453u;
  uint32_t word = ((state >> ((state >> 28u) + 4u)) ^ state) * 277803737u;
  return static_cast<float>((word >> 22u) ^ word) / 4294967296.f;
}

bool MobSystem::collides(LveWorld &world, glm::vec3 p) const {
  const float half = WIDTH / 2.f, eps = 1e-4f;
  for (int x = blockIndex(p.x - half); x <= blockIndex(p.x + half - eps); x++)
    for (int y = blockIndex(p.y - HEIGHT); y <= blockIndex(p.y - eps); y++)
      for (int z = blockIndex(p.z - half); z <= blockIndex(p.z + half - eps); z++)
        if (isSolid(world.getBlock(x, y, z)))
          return true;
  return false;
}

bool MobSystem::moveAxis(LveWorld &world, Mob &mob, int axis, float delta) {
  if (delta == 0.f)
    return false;
  glm::vec3 &feet = mob.feet;
  const float previous = feet[axis];
  feet[axis] += delta;
  if (!collides(world, feet))
    return false;
  const float half = WIDTH / 2.f;
  if (axis == 1)
    feet.y = delta > 0.f ? blockIndex(feet.y) - 0.5f - SKIN : blockIndex(feet.y - HEIGHT) + 0.5f + SKIN + HEIGHT;
  else
    feet[axis] = delta > 0.f ? blockIndex(feet[axis] + half) - 0.5f - SKIN - half
                             : blockIndex(feet[axis] - half) + 0.5f + SKIN + half;
  if (collides(world, feet))
    feet[axis] = previous;
  return true;
}

void MobSystem::physics(Mob &mob, float dt, LveWorld &world) {
  for (float t = 0.f; t < dt; t += STEP) {
    const float h = std::min(STEP, dt - t);
    const float blend = 1.f - std::exp(-(mob.onGround ? 12.f : 2.f) * h);
    mob.velocity.x += (mob.wish.x - mob.velocity.x) * blend;
    mob.velocity.z += (mob.wish.y - mob.velocity.z) * blend;
    const bool inWater = isFluid(world.getBlock(blockIndex(mob.feet.x), blockIndex(mob.feet.y - 0.9f),
                                                blockIndex(mob.feet.z)));
    if (inWater)
      mob.velocity.y = std::max(mob.velocity.y - 10.f * h, -2.f); // paddle up
    else
      mob.velocity.y = std::min(mob.velocity.y + GRAVITY * h, 60.f);

    mob.blocked = false;
    if (moveAxis(world, mob, 0, mob.velocity.x * h)) {
      mob.velocity.x = 0.f;
      mob.blocked = true;
    }
    if (moveAxis(world, mob, 2, mob.velocity.z * h)) {
      mob.velocity.z = 0.f;
      mob.blocked = true;
    }
    const float dy = mob.velocity.y * h;
    if (moveAxis(world, mob, 1, dy)) {
      mob.onGround = dy > 0.f;
      mob.velocity.y = 0.f;
    } else {
      mob.onGround = mob.velocity.y >= 0.f && collides(world, mob.feet + glm::vec3{0.f, 2.f * SKIN, 0.f});
      if (mob.onGround)
        mob.velocity.y = 0.f;
    }
    // Walked into a single block: hop up it.
    if (mob.blocked && mob.onGround && glm::dot(mob.wish, mob.wish) > 0.01f)
      mob.velocity.y = -JUMP_SPEED;
  }
}

void MobSystem::think(Mob &mob, float dt, LveWorld &world, glm::vec3 playerFeet) {
  mob.stateTimer -= dt;
  mob.fleeTimer = std::max(mob.fleeTimer - dt, 0.f);
  float speed = 0.f;
  glm::vec2 dir{0.f};
  if (mob.fleeTimer > 0.f) {
    dir = glm::vec2(mob.feet.x - playerFeet.x, mob.feet.z - playerFeet.z);
    if (glm::dot(dir, dir) < 1e-4f)
      dir = {1.f, 0.f};
    dir = glm::normalize(dir);
    speed = FLEE_SPEED;
  } else {
    if (mob.stateTimer <= 0.f) {
      // New idea: stand around or stroll somewhere.
      mob.stateTimer = 2.f + 5.f * random01(mob.rng);
      if (random01(mob.rng) < 0.35f) {
        mob.wish = {0.f, 0.f};
      } else {
        const float a = random01(mob.rng) * 6.2831853f;
        mob.wish = glm::vec2(std::sin(a), std::cos(a)) * WALK_SPEED;
      }
    }
    speed = glm::length(mob.wish);
    dir = speed > 0.f ? mob.wish / speed : glm::vec2(0.f);
  }

  // Don't walk off drops deeper than 3 blocks (fleeing is a bit braver).
  if (speed > 0.f && mob.onGround) {
    const glm::vec3 ahead = mob.feet + glm::vec3{dir.x, 0.f, dir.y} * 0.7f;
    const int x = blockIndex(ahead.x), z = blockIndex(ahead.z), y = blockIndex(mob.feet.y + 0.5f);
    bool floor = false;
    for (int d = 0; d < (mob.fleeTimer > 0.f ? 5 : 3) && !floor; d++)
      floor = isSolid(world.getBlock(x, y + d, z)) || isFluid(world.getBlock(x, y + d, z));
    if (!floor) {
      speed = 0.f;
      mob.stateTimer = 0.f; // pick something else next frame
      if (mob.fleeTimer > 0.f)
        mob.fleeTimer = 0.f;
    }
  }
  mob.wish = dir * speed;
  if (speed > 0.f)
    mob.targetYaw = std::atan2(dir.x, dir.y);

  // Turn towards where it's going, and swing limbs while moving.
  float diff = std::remainder(mob.targetYaw - mob.yaw, 6.2831853f);
  mob.yaw += diff * std::min(1.f, dt * 8.f);
  const float moving = glm::length(glm::vec2(mob.velocity.x, mob.velocity.z));
  mob.walkPhase += moving * dt * 3.2f;
}

void MobSystem::trySpawn(LveWorld &world, glm::vec3 playerFeet, float daylight) {
  // A random column 12..40 blocks away; a 2-block air gap with a solid floor near the player's
  // height, in the dark: no sky above (underground) or at night.
  const float angle = random01(spawnRng) * 6.2831853f;
  const float distance = 12.f + 28.f * random01(spawnRng);
  const int x = blockIndex(playerFeet.x + std::sin(angle) * distance);
  const int z = blockIndex(playerFeet.z + std::cos(angle) * distance);
  const int baseY = blockIndex(playerFeet.y);
  for (int attempt = 0; attempt < 48; attempt++) {
    const int y = baseY + static_cast<int>(random01(spawnRng) * 48.f) - 24;
    if (y < 3 || y >= CHUNK_SIZE_Y - 1)
      continue;
    const BlockState floor = world.getBlock(x, y + 1, z);
    if (!isSolid(floor) || !blockProperties(floor).breakable)
      continue;
    const BlockState feet = world.getBlock(x, y, z), head = world.getBlock(x, y - 1, z);
    if (isSolid(feet) || isSolid(head) || isFluid(feet) || isFluid(head) || feet == BlockState::LAVA)
      continue;
    bool covered = false;
    for (int up = 2; up < 64 && y - up >= 0 && !covered; up++)
      covered = isOpaque(world.getBlock(x, y - up, z));
    if (!covered && daylight > 0.25f)
      continue;
    Mob mob;
    mob.feet = {static_cast<float>(x), y + 0.5f - SKIN, static_cast<float>(z)};
    mob.rng = static_cast<uint32_t>(x * 73856093) ^ static_cast<uint32_t>(z * 19349663) ^ spawnRng;
    mob.yaw = mob.targetYaw = random01(mob.rng) * 6.2831853f;
    mobs.push_back(mob);
    return;
  }
}

void MobSystem::spawnAt(glm::vec3 feet, float yaw) {
  Mob mob;
  mob.feet = feet;
  mob.yaw = mob.targetYaw = yaw;
  mob.rng = spawnRng++ * 2654435761u + 1u;
  mob.stateTimer = 3.f; // stand still for a moment
  mobs.push_back(mob);
}

void MobSystem::update(float dt, LveWorld &world, glm::vec3 playerFeet, float daylight) {
  dt = std::min(dt, 0.1f);
  spawnTimer -= dt;
  if (spawnTimer <= 0.f) {
    spawnTimer = SPAWN_INTERVAL;
    if (mobs.size() < MAX_MOBS)
      trySpawn(world, playerFeet, daylight);
  }
  for (Mob &mob : mobs) {
    mob.hurtTimer = std::max(mob.hurtTimer - dt, 0.f);
    if (mob.deathTimer >= 0.f) {
      mob.deathTimer += dt;
      mob.wish = {0.f, 0.f};
    } else {
      think(mob, dt, world, playerFeet);
    }
    physics(mob, dt, world);
  }
  mobs.erase(std::remove_if(mobs.begin(), mobs.end(),
                            [&](const Mob &m) {
                              const glm::vec2 d{m.feet.x - playerFeet.x, m.feet.z - playerFeet.z};
                              return m.deathTimer > 1.2f || glm::dot(d, d) > DESPAWN_DISTANCE * DESPAWN_DISTANCE ||
                                     m.feet.y > CHUNK_SIZE_Y + 16.f;
                            }),
             mobs.end());
}

std::optional<std::pair<size_t, float>> MobSystem::raycast(glm::vec3 origin, glm::vec3 direction,
                                                            float maxDistance) const {
  std::optional<std::pair<size_t, float>> best;
  for (size_t i = 0; i < mobs.size(); i++) {
    if (mobs[i].deathTimer >= 0.f)
      continue;
    const glm::vec3 lo = mobs[i].feet - glm::vec3{WIDTH / 2.f, HEIGHT, WIDTH / 2.f};
    const glm::vec3 hi = mobs[i].feet + glm::vec3{WIDTH / 2.f, 0.f, WIDTH / 2.f};
    float tNear = 0.f, tFar = maxDistance;
    bool miss = false;
    for (int a = 0; a < 3 && !miss; a++) {
      if (std::abs(direction[a]) < 1e-6f) {
        miss = origin[a] < lo[a] || origin[a] > hi[a];
        continue;
      }
      float t0 = (lo[a] - origin[a]) / direction[a], t1 = (hi[a] - origin[a]) / direction[a];
      if (t0 > t1)
        std::swap(t0, t1);
      tNear = std::max(tNear, t0);
      tFar = std::min(tFar, t1);
      miss = tNear > tFar;
    }
    if (!miss && (!best || tNear < best->second))
      best = std::make_pair(i, tNear);
  }
  return best;
}

void MobSystem::hit(size_t index, glm::vec3 from) {
  Mob &mob = mobs[index];
  if (mob.deathTimer >= 0.f)
    return;
  mob.health--;
  mob.hurtTimer = 0.35f;
  glm::vec2 away{mob.feet.x - from.x, mob.feet.z - from.z};
  away = glm::dot(away, away) > 1e-4f ? glm::normalize(away) : glm::vec2(1.f, 0.f);
  mob.velocity += glm::vec3{away.x * 6.f, -5.f, away.y * 6.f}; // knockback (+y is down)
  mob.onGround = false;
  mob.fleeTimer = 6.f;
  if (mob.health <= 0)
    mob.deathTimer = 0.f;
}

std::vector<EntityDraw> MobSystem::draws(LveWorld &world) const {
  std::vector<EntityDraw> out;
  for (const Mob &mob : mobs) {
    // Voxel light at the head for the raster path: sky if nothing opaque is above, block light
    // from emitters within 15 blocks (falling off by distance like the voxel light).
    const int hx = blockIndex(mob.feet.x), hy = blockIndex(mob.feet.y - 1.5f), hz = blockIndex(mob.feet.z);
    bool covered = false;
    for (int up = 1; up < 64 && hy - up >= 0 && !covered; up++)
      covered = isOpaque(world.getBlock(hx, hy - up, hz));
    glm::vec3 block{0.f};
    for (auto &chunk : world.getChunksAroundPosition(LveChunk::getChunkPositionX(mob.feet.x),
                                                     LveChunk::getChunkPositionZ(mob.feet.z), 1)) {
      const auto emitters = chunk->getEmitters();
      if (!emitters)
        continue;
      for (const glm::i16vec4 &e : *emitters) {
        const glm::ivec3 p = glm::ivec3(chunk->m_pos_x * CHUNK_SIZE_X + e.x, e.y, chunk->m_pos_z * CHUNK_SIZE_Z + e.z);
        const int d = std::abs(p.x - hx) + std::abs(p.y - hy) + std::abs(p.z - hz);
        if (d < 15)
          block = glm::max(block, glm::vec3(blockProperties(static_cast<BlockState>(e.w)).lightEmission) *
                                      static_cast<float>(15 - d) / 225.f);
      }
    }
    const glm::vec4 light{covered ? 0.f : 1.f, block};
    glm::vec4 tint = mob.hurtTimer > 0.f ? glm::vec4{1.8f, 0.45f, 0.45f, 1.f} : glm::vec4{1.f};

    glm::mat4 root = glm::translate(glm::mat4{1.f}, mob.feet) * glm::rotate(glm::mat4{1.f}, mob.yaw, {0.f, 1.f, 0.f});
    if (mob.deathTimer >= 0.f) // topple over sideways
      root = root * glm::rotate(glm::mat4{1.f}, std::min(mob.deathTimer * 4.f, 1.5708f), {0.f, 0.f, 1.f});
    const float swing = std::sin(mob.walkPhase) * 0.7f *
                        std::min(1.f, glm::length(glm::vec2(mob.velocity.x, mob.velocity.z)) / WALK_SPEED);
    auto limb = [&](glm::vec3 pivot, float angle) {
      return root * glm::translate(glm::mat4{1.f}, pivot) * glm::rotate(glm::mat4{1.f}, angle, {1.f, 0.f, 0.f});
    };
    out.push_back({body, root, light, tint});
    out.push_back({head, limb(headPivot, 0.f), light, tint});
    out.push_back({leftLeg, limb(leftLegPivot, swing), light, tint});
    out.push_back({rightLeg, limb(rightLegPivot, -swing), light, tint});
    out.push_back({leftArm, limb(leftArmPivot, -swing), light, tint});
    out.push_back({rightArm, limb(rightArmPivot, swing), light, tint});
  }
  return out;
}

std::vector<EntityInstance> MobSystem::instances() const {
  std::vector<EntityInstance> out;
  for (const Mob &mob : mobs)
    out.push_back({restPose, glm::translate(glm::mat4{1.f}, mob.feet) *
                                 glm::rotate(glm::mat4{1.f}, mob.yaw, {0.f, 1.f, 0.f})});
  return out;
}

} // namespace lve
