#pragma once

#include "game/boat_sim.hpp"
#include "game/dropped_items.hpp"
#include "game/mob_sim.hpp"
#include "game/transit.hpp"
#include "gameplay/mob_system.hpp" // reuses EntityDraw, EntityInstance
#include "net/protocol.hpp"
#include "world/lve_world.hpp"

// libs
#include <glm/glm.hpp>

// std
#include <array>
#include <cstdint>
#include <map>
#include <memory>
#include <optional>
#include <utility>
#include <vector>

namespace lve {

// Renders all dynamic world entities from authoritative server snapshots via the existing
// ChunkRenderSystem::renderEntities & RtScene pipelines:
//  - BALLEFAR (underground mob with two-bone IK lighter + dynamic flame light)
//  - WildBoar (surface wildlife)
//  - Trollgeir (huge cave troll with his grein; drags prey home and grills it)
//  - Pogo-Dogo (a dog on a pogo stick, bouncing around cities)
//  - Remote players (articulated avatars with distinct shirt colours)
//  - 3D dropped items (spinning, bobbing miniature blocks/items on the ground)
class EntityRenderer {
public:
  struct Light {
    glm::vec3 position;
    glm::vec3 radiance;
  };

  EntityRenderer(LveDevice &device, LveUploadQueue &uploadQueue);

  void advanceClock(float dt) {
    lastDt = dt;
    clock += dt;
  }

  // Raycast client-side against current mob snapshots so left-click picks the targeted mob id.
  static std::optional<std::pair<uint32_t, float>> raycastMobs(const std::vector<MobSnapshot> &mobs, glm::vec3 origin,
                                                               glm::vec3 direction, float maxDistance);

  // Builds draw list (with per-entity motion vector history), RT instances, and dynamic lights.
  void build(LveWorld &world, const std::vector<MobSnapshot> &mobs, const std::vector<RemotePlayerSnapshot> &players,
             const std::vector<DroppedItem> &drops, const std::vector<BoatSnapshot> &boats,
             TransitNetwork *transit, double transitTime, glm::vec2 viewerXZ,
             std::vector<EntityDraw> &drawsOut, std::vector<EntityInstance> &instancesOut,
             std::vector<Light> &lightsOut);

private:
  struct ArmPose {
    glm::mat4 upper, fore, lighter;
  };

  ArmPose ballefarRightArmPose(float swing, float raise) const;
  glm::mat4 mobRootTransform(const MobSnapshot &m) const;
  std::shared_ptr<ChunkMesh> dropMeshFor(ItemId id);

  LveDevice &device;
  LveUploadQueue &uploadQueue;

  // BALLEFAR parts (classic + Sveise-Ballefar + Garasje-Ballefar)
  std::shared_ptr<ChunkMesh> bfBody, bfHead, bfLeftLeg, bfRightLeg, bfLeftArm, bfRightUpperArm, bfRightForearm,
      bfRestPose, bfLighter, bfFlame;
  std::shared_ptr<ChunkMesh> welderBody, welderHead, welderArm, welderTorch, welderArc, welderRestPose;
  std::shared_ptr<ChunkMesh> mechBody, mechHead, mechArm, mechWrench, mechRestPose;
  glm::vec3 bfLeftLegPivot{0.f}, bfRightLegPivot{0.f}, bfLeftArmPivot{0.f}, bfRightArmPivot{0.f}, bfHeadPivot{0.f};

  // WildBoar parts
  std::shared_ptr<ChunkMesh> boarBody, boarHead, boarLeg, boarRestPose;
  glm::vec3 boarHeadPivot{0.f};

  // Trollgeir parts (modelled 9 blocks tall, scaled per troll) + his grein, and the cave grill:
  // spit, flames, a smoke puff (unit cube, tinted) and the rope he drags his prey with.
  std::shared_ptr<ChunkMesh> trollBody, trollHead, trollLeg, trollArm, trollGrein, trollRestPose, trollDrumstick;
  std::shared_ptr<ChunkMesh> spitBar, grillFlame, smokePuff, dragRope;
  // Pogo-Dogo parts: the stick (foot, spring scaled by the squash, the rest riding on it) and the dog
  std::shared_ptr<ChunkMesh> pogoFoot, pogoSpring, pogoUpper, dogBody, dogHead, dogEar, dogTail;
  std::shared_ptr<ChunkMesh> pogoUpperRt, dogBodyRt, dogHeadRt; // slightly inset copies for ray tracing

  // Remote player parts (tinted per player via EntityDraw::tint)
  std::shared_ptr<ChunkMesh> plBody, plHead, plLeg, plArm, plRestPose;

  // Villager parts (white meshes tinted per villager via villagerColours(variant))
  std::shared_ptr<ChunkMesh> vilBody, vilHead, vilHair, vilHat, vilLeg, vilArm, vilHand;

  // Oak boat parts (hull + animated left/right oars)
  std::shared_ptr<ChunkMesh> boatHull, boatOar, boatRestPose;

  // Transit vehicles (with interiors)
  std::shared_ptr<ChunkMesh> subwayCar, trainLead, trainCoach, planeMesh;

  // Cached 0.28-block miniature meshes for dropped items (keyed by ItemId).
  std::map<ItemId, std::shared_ptr<ChunkMesh>> dropMeshes;

  // Motion-vector previous-frame transform history (keyed by unique tagged entity key).
  std::map<uint64_t, glm::mat4> previousTransforms;
  struct AnimBlend {
    float lastPhase = 0.f;
    float amp = 0.f;
  };
  std::map<uint64_t, AnimBlend> animBlends;
  float clock = 0.f;
  float lastDt = 1.f / 60.f;
};

} // namespace lve
