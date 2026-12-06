#pragma once

#include "engine/lve_buffer.hpp"
#include "engine/lve_device.hpp"
#include "engine/lve_upload_queue.hpp"

// libs
#include <glm/glm.hpp>

// std
#include <array>
#include <cstdint>
#include <memory>
#include <vector>

namespace lve {

// Packed chunk vertex (20 bytes). Positions are half floats in chunk-local space: every value we
// use (multiples of 1/8 below 256) is exact, and the format can feed acceleration structure
// builds directly.
struct ChunkVertex {
  uint16_t position[4]; // x, y, z (half floats), w = texture tile (half float, exact integer)
  uint8_t normalUv;     // bits 0-2 normal index (see NORMALS), bit 3 u, bit 4 v, bits 5-7 block id bits 8-10
  uint8_t blockId;      // BlockState bits 0-7: material table lookup (emission, fluid, ...)
  uint8_t fluidDepth;   // fluids: blocks of fluid behind the vertex x 4 (0..63.75)
  uint8_t ao;           // ambient occlusion 0 (fully occluded) .. 3 (open)
  uint8_t light[4];     // smooth sky, block r, g, b light, 0..255 (= level / 15)
  uint8_t tint[4];      // RGBA, value / 2 (so tints up to 2 fit)

  // Normal index table shared with chunk.vert: -Y is up, so index 0 points up.
  static constexpr std::array<glm::vec3, 6> NORMALS = {
      glm::vec3{0.f, -1.f, 0.f}, glm::vec3{0.f, 1.f, 0.f},  glm::vec3{-1.f, 0.f, 0.f},
      glm::vec3{1.f, 0.f, 0.f},  glm::vec3{0.f, 0.f, 1.f}, glm::vec3{0.f, 0.f, -1.f}};

  // Packs normal index, uv corner and the 11-bit block id (shaders: chunkVertexBlock / rt_common).
  void setNormalUvBlock(uint32_t normal, glm::vec2 uv, uint32_t block) {
    normalUv = static_cast<uint8_t>(normal | (uv.x > 0.5f ? 8u : 0u) | (uv.y > 0.5f ? 16u : 0u) | ((block >> 8) & 7u) << 5);
    blockId = static_cast<uint8_t>(block & 255u);
  }

  static std::vector<VkVertexInputBindingDescription> bindingDescriptions();
  static std::vector<VkVertexInputAttributeDescription> attributeDescriptions();
};
static_assert(sizeof(ChunkVertex) == 20, "ChunkVertex must stay packed");

// GPU vertex buffer of one chunk layer (non-indexed triangles, or quads drawn with an external
// index buffer for the translucent layer). Solid meshes are additionally bucketed into 8 vertical
// 32-block sections so the renderer can frustum-cull and skip buried underground cave sections.
class ChunkMesh {
public:
  static constexpr int SECTION_COUNT = 8;
  static constexpr int SECTION_HEIGHT = 32;
  struct Section {
    uint32_t firstVertex = 0;
    uint32_t vertexCount = 0;
    int minY = 256;
    int maxY = -1;
    bool hasSkyLight = false; // false => completely sealed underground (no sky light reaches any face)
  };

  // Uploads through `batch` (see LveUploadQueue); don't draw before the batch's onReady.
  static std::shared_ptr<ChunkMesh> create(LveDevice &device, const std::vector<ChunkVertex> &vertices,
                                           UploadBatch &batch);

  void setSections(const std::array<Section, SECTION_COUNT> &s) {
    sections = s;
    sectioned = true;
  }
  bool hasSections() const { return sectioned; }
  const std::array<Section, SECTION_COUNT> &getSections() const { return sections; }

  void bind(VkCommandBuffer commandBuffer) const;
  void draw(VkCommandBuffer commandBuffer) const { vkCmdDraw(commandBuffer, vertexCount, 1, 0, 0); }
  void drawRange(VkCommandBuffer commandBuffer, uint32_t firstVertex, uint32_t count) const {
    vkCmdDraw(commandBuffer, count, 1, firstVertex, 0);
  }
  uint32_t getVertexCount() const { return vertexCount; }
  VkBuffer getBuffer() const { return buffer->getBuffer(); }
  VkDeviceAddress deviceAddress() const { return buffer->deviceAddress(); } // ray tracing only

private:
  std::unique_ptr<LveBuffer> buffer;
  uint32_t vertexCount = 0;
  std::array<Section, SECTION_COUNT> sections{};
  bool sectioned = false;
};

} // namespace lve
