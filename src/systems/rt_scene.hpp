#pragma once

#include "chunk_mesh.hpp"
#include "lve_buffer.hpp"
#include "lve_chunk.hpp"
#include "lve_deletion_queue.hpp"
#include "lve_descriptors.hpp"
#include "lve_device.hpp"
#include "lve_swap_chain.hpp"

// std
#include <array>
#include <memory>
#include <vector>

namespace lve {

// One chunk's bottom-level acceleration structure: geometry 0..n-1 are its Solid (opaque),
// Cutout (alpha-tested in the ray-query candidate loop) and Translucent (glass: filters light;
// fluids are ignored by rays) meshes, in that order, skipping empty ones. Keeps the meshes alive
// (shaders read their vertices by address). Destroyed through the deletion queue.
struct ChunkBlas {
  explicit ChunkBlas(LveDevice &device) : device{device} {}
  ~ChunkBlas();
  ChunkBlas(const ChunkBlas &) = delete;
  ChunkBlas &operator=(const ChunkBlas &) = delete;

  LveDevice &device;
  VkAccelerationStructureKHR handle = VK_NULL_HANDLE;
  std::unique_ptr<LveBuffer> buffer;
  VkDeviceAddress address = 0;
  std::array<std::shared_ptr<const void>, 3> geometries{}; // by geometry index (kept alive)
  std::array<VkDeviceAddress, 3> vertexAddresses{};        // their vertex buffers
  uint32_t layers = 0;                                      // 2 bits per geometry: 0 solid, 1 cutout, 2 translucent
  uint32_t geometryCount = 0;
};

// The ray tracing scene: BLAS per chunk (built in the frame command buffer after uploads, a
// budget per frame) and a TLAS over the visible chunks rebuilt every frame (per frame in
// flight). Shaders get it through descriptor set `set(frameIndex)`:
//   binding 0: TLAS, 1: per instance 4 x uint64: vertex addresses of geometry 0..2, then the
//   layer bits (ChunkBlas::layers), 2: block texture array.
class RtScene {
public:
  static constexpr uint32_t MAX_INSTANCES = 4608; // render distance 32 = 65^2 chunks + margin

  RtScene(LveDevice &device, LveDeletionQueue &deletionQueue, VkDescriptorImageInfo blockTextures);
  ~RtScene();
  RtScene(const RtScene &) = delete;
  RtScene &operator=(const RtScene &) = delete;

  VkDescriptorSetLayout setLayout() const { return layout->getDescriptorSetLayout(); }
  VkDescriptorSet set(int frameIndex) const { return sets[frameIndex]; }

  // Builds outstanding BLASes (within budget) and this frame's TLAS. Records into cmd after the
  // upload queue's copies; ends with a barrier so later passes can trace.
  void update(VkCommandBuffer cmd, int frameIndex, const std::vector<std::shared_ptr<LveChunk>> &chunks);

  // True if any BLAS changed in the last update (reference accumulation restarts).
  bool changedLastUpdate() const { return changed; }
  uint32_t instanceCount() const { return instances; }
  size_t pendingBuilds() const { return pending; }

private:
  struct Tlas {
    VkAccelerationStructureKHR handle = VK_NULL_HANDLE;
    std::unique_ptr<LveBuffer> buffer, scratch, instances, geometry;
  };

  void createTlas(Tlas &tlas);
  void buildBlases(VkCommandBuffer cmd, const std::vector<LveChunk *> &chunks);

  LveDevice &lveDevice;
  LveDeletionQueue &deletionQueue;
  std::unique_ptr<LveDescriptorSetLayout> layout;
  std::unique_ptr<LveDescriptorPool> pool;
  std::array<Tlas, LveSwapChain::MAX_FRAMES_IN_FLIGHT> tlases;
  std::array<VkDescriptorSet, LveSwapChain::MAX_FRAMES_IN_FLIGHT> sets{};
  bool changed = false;
  uint32_t instances = 0;
  size_t pending = 0;
};

} // namespace lve
