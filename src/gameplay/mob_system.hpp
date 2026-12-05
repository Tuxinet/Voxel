#pragma once

#include "world/chunk_mesh.hpp"
#include "engine/lve_upload_queue.hpp"
#include "world/lve_world.hpp"

// libs
#include <glm/glm.hpp>

// std
#include <array>
#include <cstdint>
#include <map>
#include <memory>
#include <optional>
#include <vector>

namespace lve {

// One piece of a mob to draw: a mesh in model space (ChunkVertex, material BlockState::ENTITY),
// its model matrix, the voxel light around it (sky, block r, g, b: the raster path has no other
// light source for it) and a colour multiplier (hurt flash).
struct EntityDraw {
  std::shared_ptr<ChunkMesh> mesh;
  glm::mat4 model{1.f};
  glm::mat4 previousModel{1.f}; // last frame's (motion vectors)
  glm::vec4 light{1.f, 0.f, 0.f, 0.f};
  glm::vec4 tint{1.f};
};

// A whole mob as one rigid mesh, for ray tracing (rest pose).
struct EntityInstance {
  std::shared_ptr<ChunkMesh> mesh;
  glm::mat4 model{1.f};
};

// Mobs: spawning, AI, physics and their draw lists. Main thread only.
//
// BALLEFAR: a bearded dad in a red flannel shirt, jeans and a cap. Passive: wanders around
// (preferring the darkest way), steps up single blocks, avoids drops, flees for a while when
// hit, dies after 3 hits. When the player comes close he stops, looks at them and holds a lit
// lighter at his mouth for ~10 seconds (a real light source), then wanders on. Spawns only
// underground (caves, mineshafts...), in the darkest of a few candidate spots, day or night.
class MobSystem {
public:
  static constexpr float WIDTH = 0.6f;
  static constexpr float HEIGHT = 1.8f;

  MobSystem(LveDevice &device, LveUploadQueue &uploadQueue);

  // daylight: 0 night .. 1 day (SkyState::daylight).
  void update(float dt, LveWorld &world, glm::vec3 playerFeet, float daylightNow);
  // The nearest mob hit by a ray within maxDistance: its index and the distance.
  std::optional<std::pair<size_t, float>> raycast(glm::vec3 origin, glm::vec3 direction, float maxDistance) const;
  // Damages a mob (knockback away from `from`, flees).
  void hit(size_t index, glm::vec3 from);
  // Places a mob standing at `feet` (dev aid: VOXEL_MOB_TEST).
  void spawnAt(glm::vec3 feet, float yaw);
  // Removes all mobs (world reset).
  void clear() { mobs.clear(); }

  // Call once per frame: also remembers the part transforms for next frame's motion vectors.
  std::vector<EntityDraw> draws(LveWorld &world);
  std::vector<EntityInstance> instances() const;
  // Point lights carried by mobs (lighter flames): xyz position, w unused; colour * intensity.
  struct Light {
    glm::vec3 position;
    glm::vec3 radiance;
  };
  std::vector<Light> lights() const;
  size_t count() const { return mobs.size(); }

private:
  struct Mob {
    glm::vec3 feet{0.f};
    glm::vec3 velocity{0.f};
    float yaw = 0.f;       // facing: model +z rotated by yaw around Y
    float targetYaw = 0.f;
    glm::vec2 wish{0.f};   // horizontal walking velocity it wants
    float stateTimer = 0.f; // until the next wander decision
    float fleeTimer = 0.f;
    float hurtTimer = 0.f;
    float walkPhase = 0.f;
    float deathTimer = -1.f; // >= 0 while dying
    float lighterTime = -1.f;     // >= 0 while showing the lighter (seconds since it came out)
    float lighterDuration = 0.f;
    float lighterCooldown = 0.f;
    float headYaw = 0.f; // relative to the body (looking at the player)
    int health = 3;
    bool onGround = false;
    bool blocked = false;
    uint32_t rng = 1;
    uint32_t id = 0;
  };

  void trySpawn(LveWorld &world, glm::vec3 playerFeet, float daylight);
  // How lit a spot is (0 = pitch dark): open sky by daylight plus nearby emitters.
  float brightness(LveWorld &world, glm::ivec3 cell, float daylight) const;
  // Arm raise 0..1 and the model transform of the right arm (lighter hand).
  float lighterRaise(const Mob &mob) const;
  glm::mat4 rootTransform(const Mob &mob) const;
  // Right arm as upper arm + forearm (two-bone IK towards the mouth while showing the lighter).
  struct ArmPose {
    glm::mat4 upper, fore;
    glm::mat4 lighter; // lighter space: origin in the fist, standing upright (-y), tilted to the face
  };
  ArmPose rightArmPose(const Mob &mob, float swing) const;
  void think(Mob &mob, float dt, LveWorld &world, glm::vec3 playerFeet);
  void physics(Mob &mob, float dt, LveWorld &world);
  bool collides(LveWorld &world, glm::vec3 feet) const;
  bool moveAxis(LveWorld &world, Mob &mob, int axis, float delta);
  static float random01(uint32_t &state);

  // Model parts (model space: feet at the origin, -Y up, facing +z); limbs rotate about pivots.
  std::shared_ptr<ChunkMesh> body, head, leftLeg, rightLeg, leftArm, rightUpperArm, rightForearm, restPose, lighter,
      flame;
  glm::vec3 leftLegPivot{0.f}, rightLegPivot{0.f}, leftArmPivot{0.f}, rightArmPivot{0.f}, headPivot{0.f};

  std::vector<Mob> mobs;
  uint32_t nextId = 1;
  // Last frame's part transforms per mob id (motion vectors), slots as in draws().
  static constexpr int PART_SLOTS = 9;
  std::map<uint32_t, std::array<glm::mat4, PART_SLOTS>> previousParts;
  float clock = 0.f;     // seconds (flame flicker)
  float daylight = 1.f;  // last update's
  float spawnTimer = 0.f;
  uint32_t spawnRng = 12345u;
};

} // namespace lve
