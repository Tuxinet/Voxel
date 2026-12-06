#pragma once

#include "world/chunk_mesh.hpp"
#include "engine/lve_buffer.hpp"
#include "world/lve_chunk.hpp"
#include "engine/lve_deletion_queue.hpp"
#include "engine/lve_descriptors.hpp"
#include "engine/lve_device.hpp"
#include "engine/lve_swap_chain.hpp"
#include "gameplay/mob_system.hpp"

// std
#include <map>

// std
#include <array>
#include <chrono>
#include <future>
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
//   layer bits (ChunkBlas::layers), 2: block texture array, 3: the light grid (see
//   buildLightGrid), for ray-traced block light.
class RtScene {
public:
  static constexpr uint32_t MAX_INSTANCES = 8192; // render distance 32 chunks + city crowds + vehicles
  // Light grid: emitter blocks binned into CELL^3 cells, each listing the emitters within
  // LIGHT_RANGE blocks of it (surfaces with no listed emitter get no block light in the RT paths).
  // It spans every loaded chunk: all exposed emitters within NEAR_EMITTER_RADIUS chunks of the
  // camera, and beyond that only those under open sky (LveChunk::emitterSeesSky), since caves far
  // away can't be seen into. Sparse: cells are allocated per COLUMN_CELLS^2-cell column that a
  // light reaches, so memory follows the number of lights, not the render distance.
  static constexpr int NEAR_EMITTER_RADIUS = 8;
  static constexpr int CELL = 8;          // must match rt_common.glsl GRID_CELL
  static constexpr int COLUMN_CELLS = 4;  // must match rt_common.glsl GRID_COLUMN_CELLS
  static constexpr float LIGHT_RANGE = 16.f; // must match rt_common.glsl
  static constexpr uint32_t MAX_EMITTERS = 65536;
  static constexpr uint32_t GRID_WORDS = 1u << 22; // buffer size in uints (16 MB per frame in flight)

  RtScene(LveDevice &device, LveDeletionQueue &deletionQueue, VkDescriptorImageInfo blockTextures);
  ~RtScene();
  RtScene(const RtScene &) = delete;
  RtScene &operator=(const RtScene &) = delete;

  VkDescriptorSetLayout setLayout() const { return layout->getDescriptorSetLayout(); }
  VkDescriptorSet set(int frameIndex) const { return sets[frameIndex]; }

  // Builds outstanding BLASes (within budget) and this frame's TLAS. Records into cmd after the
  // upload queue's copies; ends with a barrier so later passes can trace.
  // `entities`: mobs (rigid meshes with a transform), added as extra instances.
  void update(VkCommandBuffer cmd, int frameIndex, const std::vector<std::shared_ptr<LveChunk>> &chunks,
              const std::vector<EntityInstance> &entities = {});

  // True if any BLAS changed in the last update (reference accumulation restarts).
  bool changedLastUpdate() const { return changed; }
  uint32_t instanceCount() const { return instances; }
  uint32_t emitterCount() const { return emitters; }
  size_t pendingBuilds() const { return pending; }

private:
  struct Tlas {
    VkAccelerationStructureKHR handle = VK_NULL_HANDLE;
    std::unique_ptr<LveBuffer> buffer, scratch, instances, geometry, emitters;
  };

  void createTlas(Tlas &tlas);
  // Keeps `lightGrid` (CPU) current: swaps in a finished background build, and starts a new one
  // (rate-limited, one at a time) when the emitters around the camera changed.
  void buildLightGrid(const std::vector<std::shared_ptr<LveChunk>> &chunks);
  // Packs `lights` (trimmed to what fits in GRID_WORDS, nearest first) into the grid layout.
  // Pure; runs on a worker thread.
  static std::vector<uint32_t> packLightGrid(std::vector<glm::vec4> &lights, glm::ivec2 minChunk, glm::ivec2 maxChunk);
  void buildBlases(VkCommandBuffer cmd, const std::vector<LveChunk *> &chunks);
  // A single opaque-geometry BLAS for a mob mesh (cached per mesh).
  std::shared_ptr<ChunkBlas> meshBlas(VkCommandBuffer cmd, const std::shared_ptr<ChunkMesh> &mesh);

  LveDevice &lveDevice;
  LveDeletionQueue &deletionQueue;
  std::unique_ptr<LveDescriptorSetLayout> layout;
  std::unique_ptr<LveDescriptorPool> pool;
  std::array<Tlas, LveSwapChain::MAX_FRAMES_IN_FLIGHT> tlases;
  std::array<VkDescriptorSet, LveSwapChain::MAX_FRAMES_IN_FLIGHT> sets{};
  bool changed = false;
  uint32_t instances = 0;
  uint32_t emitters = 0;
  // Light grid layout (uints): [0..2] origin (int), [3..5] cells per axis, [6] emitter data
  // offset, [7] emitter count, [8..] per cell (start, count) into the index list, then the index
  // list, then per emitter 4 floats (world position, block id).
  std::map<const ChunkMesh *, std::shared_ptr<ChunkBlas>> entityBlases;
  std::vector<uint32_t> lightGrid;
  uint64_t lightGridSignature = 0;
  uint64_t lightGridVersion = 0;
  struct LightGridBuild {
    std::vector<uint32_t> words;
    uint32_t lights = 0;
  };
  static constexpr std::chrono::milliseconds LIGHT_GRID_INTERVAL{200};
  std::future<LightGridBuild> lightGridJob;
  std::chrono::steady_clock::time_point lastLightGridStart{};
  std::array<uint64_t, LveSwapChain::MAX_FRAMES_IN_FLIGHT> uploadedGridVersion{};
  std::array<uint64_t, LveSwapChain::MAX_FRAMES_IN_FLIGHT> builtTlasSignature{};
  std::array<uint32_t, LveSwapChain::MAX_FRAMES_IN_FLIGHT> builtInstanceCount{};
  size_t pending = 0;
};

} // namespace lve
