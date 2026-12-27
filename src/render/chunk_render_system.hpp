#pragma once

#include "world/lve_chunk.hpp"
#include "gameplay/mob_system.hpp"
#include "engine/lve_camera.hpp"
#include "engine/lve_device.hpp"
#include "lve_frame_info.hpp"
#include "engine/lve_game_object.hpp"
#include "engine/lve_pipeline.hpp"
#include "engine/lve_descriptors.hpp"
#include "engine/lve_buffer.hpp"
#include "engine/lve_thread_pool.h"

// std
#include <array>
#include <cstddef>
#include <cstdint>
#include <cstdlib>
#include <memory>
#include <vector>
#include <vulkan/vulkan_core.h>

#include "distant_terrain.hpp"

namespace lve {
class ChunkRenderSystem {
public:
  // textureSet (set 1) holds the block texture array; its layout is textureSetLayout.
  // Opaque layers render into the G-buffer, the translucent layer into the HDR target (dynamic
  // rendering; formats from DeferredRenderer).
  // rtSceneSetLayout (optional): RtScene's set, for the ray-traced translucent variant.
  ChunkRenderSystem(LveDevice &device, VkDescriptorSetLayout globalSetLayout, VkDescriptorSetLayout textureSetLayout,
                    VkDescriptorSet textureSet, VkDescriptorSetLayout rtSceneSetLayout = VK_NULL_HANDLE);
  ~ChunkRenderSystem();

  ChunkRenderSystem(const ChunkRenderSystem &) = delete;
  ChunkRenderSystem &operator=(const ChunkRenderSystem &) = delete;

  // Opaque layers (Solid, then Cutout). Also kicks off meshing jobs for dirty chunks.
  // When `cameraAboveGround` is true, completely enclosed underground cave sections (no sky light)
  // on distant chunks (> 2 chunks away) are skipped.
  void renderChunks(FrameInfo &frameInfo, bool cameraAboveGround = false);
  // Translucent layer (water). Call after all opaque geometry: blended, no depth writes,
  // chunks drawn back to front.
  // With rtSceneSet, water reflections and shadows are ray traced.
  // `distantWater` (behind all chunks, far to near) goes first.
  void renderTranslucent(FrameInfo &frameInfo, VkDescriptorSet rtSceneSet = VK_NULL_HANDLE,
                         const std::vector<DistantDraw> &distantWater = {});
  // Simplified terrain beyond the chunks into the G-buffer. Call after renderChunks (same rendering, and it
  // sets the frustum), so near terrain hides it cheaply.
  void renderDistant(FrameInfo &frameInfo, const std::vector<DistantDraw> &draws);
  // Mobs into the G-buffer (after renderChunks, same rendering).
  void renderEntities(FrameInfo &frameInfo, const std::vector<EntityDraw> &entities);
  // Opaque layers (and mobs) into the current shadow cascade, culled to its light-space box and to faces
  // turned towards the light. skipBuried leaves out sections without any sky light, !plants grass and flowers.
  void renderShadowCasters(FrameInfo &frameInfo, const glm::mat4 &lightViewProjection, glm::vec3 toLight, bool skipBuried,
                           bool plants,
                           const std::vector<EntityDraw> &entities = {});

  // Drops queued meshing jobs and waits for running ones. Call before vkDeviceWaitIdle at
  // shutdown, since workers submit to the graphics queue. Safe to call more than once.
  void stopMeshing();

  // Per-quad translucent sorting (debug toggle; Settings::translucentSorting).
  bool sortingEnabled = true;
  // Block material table (set 2 of the chunk pipelines; also used by deferred lighting).
  VkDescriptorSetLayout getMaterialSetLayout() const { return materialSetLayout->getDescriptorSetLayout(); }
  VkDescriptorSet getMaterialSet() const { return materialSet; }
  // Chunks that passed frustum culling last frame (stats).
  size_t getDrawnChunks() const { return drawnChunks; }

private:
  void createMaterials();
  void createPipelineLayout(VkDescriptorSetLayout globalSetLayout, VkDescriptorSetLayout textureSetLayout);
  void createPipelines();
  void bindDescriptorSets(FrameInfo &frameInfo);
  void bindQuadIndices(VkCommandBuffer cmd);
  void drawDistant(FrameInfo &frameInfo, const std::vector<DistantDraw> &draws);
  // Draws a sectioned mesh's faces, limited to the directions (bit per ChunkMesh::Section group) that
  // visibleDirections(section) returns. bindMesh runs before the first draw, if there is one.
  template <typename Visible, typename Bind>
  void drawSections(VkCommandBuffer cmd, const ChunkMesh &mesh, Visible &&visibleDirections, Bind &&bindMesh);
  void drawLayer(FrameInfo &frameInfo, LveChunk &chunk, RenderLayer layer, bool plants = true);
  void drawSolidSectioned(FrameInfo &frameInfo, LveChunk &chunk, bool skipBuried);
  void updateFrustum(const glm::mat4 &viewProjection);
  bool isBoxVisible(const glm::vec3 &lo, const glm::vec3 &hi) const;
  bool isVisible(const LveChunk &chunk) const;
  void drawTranslucent(FrameInfo &frameInfo, LveChunk &chunk);
  void scheduleSort(const std::shared_ptr<LveChunk> &chunk, const TranslucentDraw &draw, glm::vec3 camera,
                    float distanceSquared);

  LveDevice &lveDevice;

  std::unique_ptr<LvePipeline> solidPipeline;
  std::unique_ptr<LvePipeline> cutoutPipeline;
  std::unique_ptr<LvePipeline> translucentPipeline;
  std::unique_ptr<LvePipeline> translucentRtPipeline;
  VkPipelineLayout rtPipelineLayout = VK_NULL_HANDLE;
  std::unique_ptr<LvePipeline> entityPipeline;
  std::unique_ptr<LvePipeline> shadowSolidPipeline;
  std::unique_ptr<LvePipeline> shadowCutoutPipeline;
  VkPipelineLayout pipelineLayout;
  std::unique_ptr<LveBuffer> quadIndexBuffer; // ChunkMesh::quadIndices, for every indexed chunk mesh
  VkDescriptorSet textureSet;
  // Set 2: per-block material table (emission, fluid absorption, texture animation).
  std::unique_ptr<LveDescriptorSetLayout> materialSetLayout;
  std::unique_ptr<LveDescriptorPool> materialPool;
  std::unique_ptr<LveBuffer> materialBuffer;
  VkDescriptorSet materialSet = VK_NULL_HANDLE;
  struct DirtyCandidate {
    uint8_t tier; // 0 = immediate neighbourhood, 1 = in frustum, 2 = outside frustum
    float distSq;
    size_t chunkIndex;
  };
  std::array<glm::vec4, 6> frustum{}; // world-space planes (xyz normal, w offset), inside >= 0
  std::vector<std::pair<float, LveChunk *>> visibleChunks;
  std::vector<DirtyCandidate> dirtyCandidates;
  size_t drawnChunks = 0;

  LveThreadPool pool;
};
} // namespace lve