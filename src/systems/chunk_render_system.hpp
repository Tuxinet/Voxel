#pragma once

#include "lve_chunk.hpp"
#include "lve_camera.hpp"
#include "lve_device.hpp"
#include "lve_frame_info.hpp"
#include "lve_game_object.hpp"
#include "lve_pipeline.hpp"
#include "lve_thread_pool.h"

// std
#include <cstdlib>
#include <memory>
#include <vector>
#include <vulkan/vulkan_core.h>

namespace lve {
class ChunkRenderSystem {
public:
  // textureSet (set 1) holds the block texture array; its layout is textureSetLayout.
  ChunkRenderSystem(LveDevice &device, VkRenderPass renderPass, VkDescriptorSetLayout globalSetLayout,
                    VkDescriptorSetLayout textureSetLayout, VkDescriptorSet textureSet);
  ~ChunkRenderSystem();

  ChunkRenderSystem(const ChunkRenderSystem &) = delete;
  ChunkRenderSystem &operator=(const ChunkRenderSystem &) = delete;

  // Opaque layers (Solid, then Cutout). Also kicks off meshing jobs for dirty chunks.
  void renderChunks(FrameInfo &frameInfo);
  // Translucent layer (water). Call after all opaque geometry: blended, no depth writes,
  // chunks drawn back to front.
  void renderTranslucent(FrameInfo &frameInfo);

  // Drops queued meshing jobs and waits for running ones. Call before vkDeviceWaitIdle at
  // shutdown, since workers submit to the graphics queue. Safe to call more than once.
  void stopMeshing();

private:
  void createPipelineLayout(VkDescriptorSetLayout globalSetLayout, VkDescriptorSetLayout textureSetLayout);
  void createPipelines(VkRenderPass renderPass);
  void bindDescriptorSets(FrameInfo &frameInfo);
  void drawLayer(FrameInfo &frameInfo, LveChunk &chunk, RenderLayer layer);
  void drawTranslucent(FrameInfo &frameInfo, LveChunk &chunk);
  void scheduleSort(const std::shared_ptr<LveChunk> &chunk, const TranslucentDraw &draw, glm::vec3 camera,
                    float distanceSquared);

  LveDevice &lveDevice;

  std::unique_ptr<LvePipeline> solidPipeline;
  std::unique_ptr<LvePipeline> cutoutPipeline;
  std::unique_ptr<LvePipeline> translucentPipeline;
  VkPipelineLayout pipelineLayout;
  VkDescriptorSet textureSet;
  // Dev aid: VOXEL_NO_SORT=1 disables per-quad translucent sorting (to compare against).
  const bool sortingEnabled = std::getenv("VOXEL_NO_SORT") == nullptr;

  LveThreadPool pool;
};
} // namespace lve