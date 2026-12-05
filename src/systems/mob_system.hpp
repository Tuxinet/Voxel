#pragma once

#include "chunk_mesh.hpp"
#include "lve_upload_queue.hpp"
#include "lve_world.hpp"

// libs
#include <glm/glm.hpp>

// std
#include <array>
#include <cstdint>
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
// BALLEFAR: a bearded dad in a red flannel shirt, jeans and a cap. Passive: wanders around,
// steps up single blocks, avoids drops, flees for a while when hit, dies after 3 hits. Spawns in
// the dark: underground (no sky above) or on the surface at night; despawns far from the player.
class MobSystem {
public:
  static constexpr float WIDTH = 0.6f;
  static constexpr float HEIGHT = 1.8f;

  MobSystem(LveDevice &device, LveUploadQueue &uploadQueue);

  // daylight: 0 night .. 1 day (SkyState::daylight).
  void update(float dt, LveWorld &world, glm::vec3 playerFeet, float daylight);
  // The nearest mob hit by a ray within maxDistance: its index and the distance.
  std::optional<std::pair<size_t, float>> raycast(glm::vec3 origin, glm::vec3 direction, float maxDistance) const;
  // Damages a mob (knockback away from `from`, flees).
  void hit(size_t index, glm::vec3 from);
  // Places a mob standing at `feet` (dev aid: VOXEL_MOB_TEST).
  void spawnAt(glm::vec3 feet, float yaw);
  // Removes all mobs (world reset).
  void clear() { mobs.clear(); }

  std::vector<EntityDraw> draws(LveWorld &world) const;
  std::vector<EntityInstance> instances() const;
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
    int health = 3;
    bool onGround = false;
    bool blocked = false;
    uint32_t rng = 1;
  };

  void trySpawn(LveWorld &world, glm::vec3 playerFeet, float daylight);
  void think(Mob &mob, float dt, LveWorld &world, glm::vec3 playerFeet);
  void physics(Mob &mob, float dt, LveWorld &world);
  bool collides(LveWorld &world, glm::vec3 feet) const;
  bool moveAxis(LveWorld &world, Mob &mob, int axis, float delta);
  static float random01(uint32_t &state);

  // Model parts (model space: feet at the origin, -Y up, facing +z); limbs rotate about pivots.
  std::shared_ptr<ChunkMesh> body, head, leftLeg, rightLeg, leftArm, rightArm, restPose;
  glm::vec3 leftLegPivot{0.f}, rightLegPivot{0.f}, leftArmPivot{0.f}, rightArmPivot{0.f}, headPivot{0.f};

  std::vector<Mob> mobs;
  float spawnTimer = 0.f;
  uint32_t spawnRng = 12345u;
};

} // namespace lve
