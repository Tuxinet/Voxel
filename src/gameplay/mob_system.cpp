#include "mob_system.hpp"

#include "world/block_textures.hpp"
#include "world/lve_block.hpp"

// libs
#include <glm/gtc/matrix_transform.hpp>
#include <glm/gtc/packing.hpp>
#include <glm/gtc/quaternion.hpp>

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
constexpr float LIGHTER_DISTANCE = 6.f;   // the player this close: out comes the lighter
constexpr float LIGHTER_COOLDOWN = 12.f;
// Right arm: upper arm (shoulder -> elbow, UPPER_ARM long) and forearm (elbow -> fist). Showing
// the lighter, IK brings the fist to FIST_TARGET in front of the chin; the lighter stands upright
// in the fist (tilted a little towards the face), so its flame is in front of the mouth (model
// space; the beard's front is at z = 0.29).
constexpr float UPPER_ARM = 0.3f;
constexpr glm::vec3 FIST_IN_FOREARM{0.f, 0.225f, 0.f}; // centre of the hand box (0.15..0.30)
// In front of the chin, nearly centred (the arm's reach of 0.525 doesn't allow more), so the
// upright lighter's flame is right in front of the mouth; the forearm comes across in front of
// the chest, roughly horizontal, and the elbow bends visibly.
constexpr glm::vec3 FIST_TARGET{0.06f, -1.33f, 0.38f};
constexpr glm::vec3 FLAME_IN_LIGHTER{0.f, -0.25f, 0.f};

int blockIndex(float c) { return static_cast<int>(std::floor(c + 0.5f)); }
bool isSolid(BlockState s) { return blockProperties(s).solid; }
bool isOpaque(BlockState s) { return blockProperties(s).lightOpacity >= 15; }

// Faces in ChunkVertex::NORMALS order.
constexpr Face FACE_ORDER[6] = {Face::Top, Face::Bottom, Face::Left, Face::Right, Face::Nose, Face::Tail};

ChunkVertex packVertex(glm::vec3 p, uint32_t normal, glm::vec2 uv, glm::vec3 tint,
                       BlockState material = BlockState::ENTITY, uint32_t tile = tex::SNOW) {
  ChunkVertex v{};
  v.position[0] = glm::packHalf1x16(p.x);
  v.position[1] = glm::packHalf1x16(p.y);
  v.position[2] = glm::packHalf1x16(p.z);
  v.position[3] = glm::packHalf1x16(static_cast<float>(tile)); // plain white tile, tinted
  v.normalUv = static_cast<uint8_t>(normal | (uv.x > 0.5f ? 8u : 0u) | (uv.y > 0.5f ? 16u : 0u));
  v.blockId = static_cast<uint8_t>(material);
  v.ao = 3;
  v.light[0] = 255;
  for (int i = 0; i < 3; i++)
    v.tint[i] = static_cast<uint8_t>(std::clamp(tint[i] * 0.5f * 255.f + 0.5f, 0.f, 255.f));
  v.tint[3] = 128; // alpha 1 (stored / 2)
  return v;
}

// An axis-aligned box [lo, hi] (model space) as 12 triangles.
void appendBox(std::vector<ChunkVertex> &out, glm::vec3 lo, glm::vec3 hi, glm::vec3 tint,
               BlockState material = BlockState::ENTITY, uint32_t tile = tex::SNOW) {
  for (uint32_t i = 0; i < 6; i++) {
    for (const auto &vert : Block::faceVertices(FACE_ORDER[i])) {
      const glm::vec3 p = lo + (vert.position + 0.5f) * (hi - lo);
      out.push_back(packVertex(p, i, vert.uv, tint, material, tile));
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
// Right arm in two parts (pivots: shoulder, elbow).
void upperArmBoxes(std::vector<ChunkVertex> &v, glm::vec3 o) {
  appendBox(v, o + glm::vec3{-0.1f, -0.05f, -0.1f}, o + glm::vec3{0.1f, UPPER_ARM, 0.1f}, SHIRT);
}
void forearmBoxes(std::vector<ChunkVertex> &v, glm::vec3 o) {
  appendBox(v, o + glm::vec3{-0.1f, -0.03f, -0.1f}, o + glm::vec3{0.1f, 0.15f, 0.1f}, SHIRT);
  appendBox(v, o + glm::vec3{-0.09f, 0.15f, -0.09f}, o + glm::vec3{0.09f, 0.3f, 0.09f}, SKIN_COLOUR);
}
void armBoxes(std::vector<ChunkVertex> &v, glm::vec3 o) {
  appendBox(v, o + glm::vec3{-0.1f, -0.05f, -0.1f}, o + glm::vec3{0.1f, 0.45f, 0.1f}, SHIRT);
  appendBox(v, o + glm::vec3{-0.09f, 0.45f, -0.09f}, o + glm::vec3{0.09f, 0.6f, 0.09f}, SKIN_COLOUR);
}
// Voxel-style block light at a cell from emitters within 15 blocks (Manhattan falloff), 0..1 rgb.
glm::vec3 blockLightAt(LveWorld &world, glm::ivec3 cell) {
  glm::vec3 block{0.f};
  // The 3x3 loaded chunks around the cell (findChunk: getChunksAroundPosition would replace the
  // frame's cached chunk list).
  const int ccx = LveChunk::getChunkPositionX(static_cast<float>(cell.x));
  const int ccz = LveChunk::getChunkPositionZ(static_cast<float>(cell.z));
  for (int i = 0; i < 9; i++) {
    const auto chunk = world.findChunk(ccx + i / 3 - 1, ccz + i % 3 - 1);
    if (!chunk)
      continue;
    const auto emitters = chunk->getEmitters();
    if (!emitters)
      continue;
    for (const glm::i16vec4 &e : *emitters) {
      const glm::ivec3 p{chunk->m_pos_x * CHUNK_SIZE_X + e.x, e.y, chunk->m_pos_z * CHUNK_SIZE_Z + e.z};
      const int d = std::abs(p.x - cell.x) + std::abs(p.y - cell.y) + std::abs(p.z - cell.z);
      if (d < 15)
        block = glm::max(block, glm::vec3(blockProperties(static_cast<BlockState>(e.w)).lightEmission) *
                                    static_cast<float>(15 - d) / 225.f);
    }
  }
  return block;
}

bool skyCovered(LveWorld &world, glm::ivec3 cell) {
  for (int up = 1; up < 64 && cell.y - up >= 0; up++)
    if (isOpaque(world.getBlock(cell.x, cell.y - up, cell.z)))
      return true;
  return false;
}
} // namespace

float MobSystem::brightness(LveWorld &world, glm::ivec3 cell, float daylightNow) const {
  const glm::vec3 block = blockLightAt(world, cell);
  return (skyCovered(world, cell) ? 0.f : daylightNow) + std::max(block.r, std::max(block.g, block.b));
}

float MobSystem::lighterRaise(const Mob &mob) const {
  if (mob.lighterTime < 0.f)
    return 0.f;
  return std::min(1.f, mob.lighterTime * 4.f) * std::clamp((mob.lighterDuration - mob.lighterTime) * 4.f, 0.f, 1.f);
}

glm::mat4 MobSystem::rootTransform(const Mob &mob) const {
  glm::mat4 root = glm::translate(glm::mat4{1.f}, mob.feet) * glm::rotate(glm::mat4{1.f}, mob.yaw, {0.f, 1.f, 0.f});
  if (mob.deathTimer >= 0.f) // topple over sideways
    root = root * glm::rotate(glm::mat4{1.f}, std::min(mob.deathTimer * 4.f, 1.5708f), {0.f, 0.f, 1.f});
  return root;
}

MobSystem::ArmPose MobSystem::rightArmPose(const Mob &mob, float swing) const {
  const float raise = lighterRaise(mob);
  const glm::quat walk = glm::angleAxis(swing, glm::vec3{1.f, 0.f, 0.f}); // straight arm swinging
  glm::quat upper = walk, fore = walk;
  if (raise > 0.f) {
    // Two-bone IK: elbow out to the side and down, forearm pointing at the target.
    const float l1 = UPPER_ARM, l2 = FIST_IN_FOREARM.y;
    const glm::vec3 toTarget = FIST_TARGET - rightArmPivot;
    const float d = std::clamp(glm::length(toTarget), std::abs(l1 - l2) + 1e-3f, l1 + l2 - 1e-3f);
    const glm::vec3 dir = glm::normalize(toTarget);
    const float along = (l1 * l1 - l2 * l2 + d * d) / (2.f * d);
    const float out = std::sqrt(std::max(l1 * l1 - along * along, 0.f));
    // Elbow out to the side, a little down and forward: it ends up in front of the chest and
    // outside the body's width (+x out, +y down, +z forward).
    const glm::vec3 hint{1.f, 1.2f, 0.3f};
    const glm::vec3 bend = glm::normalize(hint - dir * glm::dot(dir, hint));
    const glm::vec3 elbow = rightArmPivot + dir * along + bend * out;
    const glm::vec3 target = rightArmPivot + dir * d;
    const glm::vec3 down{0.f, 1.f, 0.f}; // the parts' own axis
    upper = glm::slerp(walk, glm::quat(down, glm::normalize(elbow - rightArmPivot)), raise);
    fore = glm::slerp(walk, glm::quat(down, glm::normalize(target - elbow)), raise);
  }
  const glm::mat4 root = rootTransform(mob);
  const glm::vec3 elbow = rightArmPivot + upper * glm::vec3{0.f, UPPER_ARM, 0.f};
  const glm::vec3 fist = elbow + fore * FIST_IN_FOREARM;
  // The lighter stands straight up in the fist (model axes: wide side along x, i.e. along the
  // forearm coming across the chest; its bottom inside the hand, top, cap and flame above it).
  return {root * glm::translate(glm::mat4{1.f}, rightArmPivot) * glm::mat4_cast(upper),
          root * glm::translate(glm::mat4{1.f}, elbow) * glm::mat4_cast(fore),
          root * glm::translate(glm::mat4{1.f}, fist)};
}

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
  rightUpperArm = make([&](auto &v) { upperArmBoxes(v, zero); });
  rightForearm = make([&](auto &v) { forearmBoxes(v, zero); });
  // Lighter (in the right hand, arm space) and its flame (emissive: the torch's material).
  // A red Bic standing upright in the fist (lighter space: origin in the fist, -y up): its top
  // sticks out above the hand, silver cap, two-part flame.
  lighter = make([&](auto &v) {
    appendBox(v, {-0.05f, -0.15f, -0.03f}, {0.05f, 0.06f, 0.03f}, {0.6f, 0.02f, 0.02f});
    appendBox(v, {-0.052f, -0.18f, -0.032f}, {0.052f, -0.15f, 0.032f}, {0.45f, 0.45f, 0.48f});
  });
  flame = make([&](auto &v) {
    appendBox(v, {-0.022f, -0.25f, -0.022f}, {0.022f, -0.18f, 0.022f}, {1.f, 0.45f, 0.1f}, BlockState::TORCH, tex::LAVA);
    appendBox(v, {-0.012f, -0.3f, -0.012f}, {0.012f, -0.23f, 0.012f}, {1.f, 0.9f, 0.5f}, BlockState::TORCH, tex::LAVA);
  });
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
    else if (mob.onGround && mob.velocity.y >= 0.f)
      mob.velocity.y = 0.f; // resting (see PlayerController::step)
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
  mob.lighterCooldown = std::max(mob.lighterCooldown - dt, 0.f);
  float speed = 0.f;
  glm::vec2 dir{0.f};

  // The player came close: stop, turn to them and hold the lighter up for a few seconds.
  const glm::vec2 toPlayer{playerFeet.x - mob.feet.x, playerFeet.z - mob.feet.z};
  const float playerDistance = glm::length(toPlayer);
  if (mob.lighterTime < 0.f && mob.lighterCooldown <= 0.f && mob.fleeTimer <= 0.f &&
      playerDistance < LIGHTER_DISTANCE && std::abs(playerFeet.y - mob.feet.y) < 4.f) {
    mob.lighterTime = 0.f;
    mob.lighterDuration = 10.f + 2.f * random01(mob.rng);
  }
  float headTarget = 0.f;
  if (mob.lighterTime >= 0.f) {
    mob.lighterTime += dt;
    if (mob.lighterTime >= mob.lighterDuration || mob.fleeTimer > 0.f) {
      mob.lighterTime = -1.f;
      mob.lighterCooldown = LIGHTER_COOLDOWN;
      mob.stateTimer = 0.f; // back to wandering
    } else {
      mob.wish = {0.f, 0.f};
      if (playerDistance > 1e-3f) {
        const float toward = std::atan2(toPlayer.x, toPlayer.y);
        mob.targetYaw = toward;
        headTarget = std::clamp(std::remainder(toward - mob.yaw, 6.2831853f), -1.f, 1.f);
      }
    }
  }

  if (mob.lighterTime >= 0.f) {
    // standing still, looking at the player (handled below)
  } else if (mob.fleeTimer > 0.f) {
    dir = glm::vec2(mob.feet.x - playerFeet.x, mob.feet.z - playerFeet.z);
    if (glm::dot(dir, dir) < 1e-4f)
      dir = {1.f, 0.f};
    dir = glm::normalize(dir);
    speed = FLEE_SPEED;
  } else {
    if (mob.stateTimer <= 0.f) {
      // New idea: stand around or stroll somewhere.
      mob.stateTimer = 2.f + 5.f * random01(mob.rng);
      // He likes it dark: already in the dark he mostly lingers; otherwise he heads for the
      // darkest of 8 directions (a bit of randomness so he doesn't get stuck).
      const glm::ivec3 here{blockIndex(mob.feet.x), blockIndex(mob.feet.y - 1.5f), blockIndex(mob.feet.z)};
      const bool dark = brightness(world, here, daylight) < 0.05f;
      if (random01(mob.rng) < (dark ? 0.55f : 0.15f)) {
        mob.wish = {0.f, 0.f};
      } else {
        const float a0 = random01(mob.rng) * 6.2831853f;
        float best = 1e9f;
        glm::vec2 bestDir{0.f, 1.f};
        for (int k = 0; k < 8; k++) {
          const float a = a0 + k * 0.7853982f;
          const glm::vec2 d{std::sin(a), std::cos(a)};
          const glm::ivec3 cell{blockIndex(mob.feet.x + d.x * 5.f), here.y, blockIndex(mob.feet.z + d.y * 5.f)};
          const float score = brightness(world, cell, daylight) + 0.1f * random01(mob.rng) +
                              (isSolid(world.getBlock(cell.x, cell.y, cell.z)) ? 0.5f : 0.f);
          if (score < best) {
            best = score;
            bestDir = d;
          }
        }
        mob.wish = bestDir * WALK_SPEED;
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

  // Turn towards where it's going (or the player), and swing limbs while moving.
  float diff = std::remainder(mob.targetYaw - mob.yaw, 6.2831853f);
  mob.yaw += diff * std::min(1.f, dt * 8.f);
  mob.headYaw += (headTarget - mob.headYaw) * std::min(1.f, dt * 6.f);
  const float moving = glm::length(glm::vec2(mob.velocity.x, mob.velocity.z));
  mob.walkPhase += moving * dt * 3.2f;
}

void MobSystem::trySpawn(LveWorld &world, glm::vec3 playerFeet, float daylight) {
  // A random column 12..40 blocks away; a 2-block air gap with a solid floor near the player's
  // height, underground (something opaque above within 64 blocks).
  const float angle = random01(spawnRng) * 6.2831853f;
  const float distance = 12.f + 28.f * random01(spawnRng);
  const int x = blockIndex(playerFeet.x + std::sin(angle) * distance);
  const int z = blockIndex(playerFeet.z + std::cos(angle) * distance);
  const int baseY = blockIndex(playerFeet.y);
  // Up to 4 valid spots in this column range; the darkest wins (he likes it dark).
  int found = 0;
  float bestBrightness = 1e9f;
  glm::ivec3 best{0};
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
    if (!covered)
      continue; // underground only (caves, mineshafts...), day or night
    const float b = brightness(world, {x, y - 1, z}, daylight);
    if (b < bestBrightness) {
      bestBrightness = b;
      best = glm::ivec3{x, y, z};
    }
    if (++found >= 4)
      break;
  }
  if (found == 0)
    return;
  Mob mob;
  mob.feet = {static_cast<float>(best.x), best.y + 0.5f - SKIN, static_cast<float>(best.z)};
  mob.rng = static_cast<uint32_t>(best.x * 73856093) ^ static_cast<uint32_t>(best.z * 19349663) ^ spawnRng;
  mob.yaw = mob.targetYaw = random01(mob.rng) * 6.2831853f;
  mob.id = nextId++;
  mobs.push_back(mob);
}

void MobSystem::spawnAt(glm::vec3 feet, float yaw) {
  Mob mob;
  mob.feet = feet;
  mob.yaw = mob.targetYaw = yaw;
  mob.rng = spawnRng++ * 2654435761u + 1u;
  mob.id = nextId++;
  mob.stateTimer = 30.f; // stand still (dev aid: waits for the player to come close)
  mobs.push_back(mob);
}

void MobSystem::update(float dt, LveWorld &world, glm::vec3 playerFeet, float daylightNow) {
  dt = std::min(dt, 0.1f);
  daylight = daylightNow;
  clock += dt;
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

std::vector<EntityDraw> MobSystem::draws(LveWorld &world) {
  std::vector<EntityDraw> out;
  std::map<uint32_t, std::array<glm::mat4, PART_SLOTS>> current;
  for (const Mob &mob : mobs) {
    // Voxel light at the head for the raster path: sky if nothing opaque is above, block light
    // from emitters within 15 blocks (falling off by distance like the voxel light).
    const glm::ivec3 headCell{blockIndex(mob.feet.x), blockIndex(mob.feet.y - 1.5f), blockIndex(mob.feet.z)};
    const glm::vec4 light{skyCovered(world, headCell) ? 0.f : 1.f, blockLightAt(world, headCell)};
    const glm::vec4 tint = mob.hurtTimer > 0.f ? glm::vec4{1.8f, 0.45f, 0.45f, 1.f} : glm::vec4{1.f};

    const glm::mat4 root = rootTransform(mob);
    const float swing = std::sin(mob.walkPhase) * 0.7f *
                        std::min(1.f, glm::length(glm::vec2(mob.velocity.x, mob.velocity.z)) / WALK_SPEED);
    auto limb = [&](glm::vec3 pivot, float angle) {
      return root * glm::translate(glm::mat4{1.f}, pivot) * glm::rotate(glm::mat4{1.f}, angle, {1.f, 0.f, 0.f});
    };
    const ArmPose arm = rightArmPose(mob, swing);
    // Part slots (also used for last frame's transforms).
    const std::array<glm::mat4, PART_SLOTS> parts{
        root,
        root * glm::translate(glm::mat4{1.f}, headPivot) * glm::rotate(glm::mat4{1.f}, mob.headYaw, {0.f, 1.f, 0.f}),
        limb(leftLegPivot, swing),
        limb(rightLegPivot, -swing),
        limb(leftArmPivot, -swing),
        arm.upper,
        arm.fore,
        arm.lighter,
        arm.lighter};
    const auto previous = previousParts.find(mob.id);
    auto draw = [&](const std::shared_ptr<ChunkMesh> &mesh, int slot, glm::vec4 partTint) {
      const glm::mat4 before = previous != previousParts.end() ? previous->second[slot] : parts[slot];
      out.push_back({mesh, parts[slot], before, light, partTint});
    };
    draw(body, 0, tint);
    draw(head, 1, tint);
    draw(leftLeg, 2, tint);
    draw(rightLeg, 3, tint);
    draw(leftArm, 4, tint);
    draw(rightUpperArm, 5, tint);
    draw(rightForearm, 6, tint);
    if (lighterRaise(mob) > 0.f) {
      draw(lighter, 7, tint);
      draw(flame, 8, glm::vec4{1.f});
    }
    current[mob.id] = parts;
  }
  previousParts = std::move(current);
  return out;
}

std::vector<MobSystem::Light> MobSystem::lights() const {
  std::vector<Light> out;
  for (size_t i = 0; i < mobs.size(); i++) {
    const Mob &mob = mobs[i];
    const float raise = lighterRaise(mob);
    if (raise <= 0.f)
      continue;
    const float flicker = 0.85f + 0.1f * std::sin(clock * 31.f + static_cast<float>(i) * 1.7f) +
                          0.05f * std::sin(clock * 57.f + static_cast<float>(i));
    const glm::vec3 position = glm::vec3(rightArmPose(mob, 0.f).lighter * glm::vec4(FLAME_IN_LIGHTER, 1.f));
    out.push_back({position, glm::vec3{1.f, 0.55f, 0.18f} * 0.35f * raise * flicker});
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
