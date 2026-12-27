#pragma once

#include "engine/lve_buffer.hpp"
#include "engine/lve_device.hpp"
#include "engine/lve_upload_queue.hpp"

// libs
#include <glm/glm.hpp>

// std
#include <algorithm>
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
    // The section's faces are grouped by normal (ChunkVertex::NORMALS order), so directions facing
    // away from the viewer are skipped without running their vertices: direction d starts at
    // firstVertex + directionStart[d] and ends at directionStart[d + 1]. Directions 6..11 are 0..5 again for
    // faces no sky light reaches (caves), which are skipped from far away.
    static constexpr uint32_t GROUPS = 12;
    std::array<uint32_t, GROUPS + 1> directionStart{};
  };
  // Faces are stored as 4 vertices and drawn through one shared index buffer (6 per quad, see
  // quadIndices) of this many quads.
  static constexpr uint32_t MAX_INDEXED_QUADS = 1u << 18;
  static std::vector<uint32_t> quadIndices();

  // Uploads through `batch` (see LveUploadQueue); don't draw before the batch's onReady.
  static std::shared_ptr<ChunkMesh> create(LveDevice &device, const std::vector<ChunkVertex> &vertices,
                                           UploadBatch &batch);
  // Same for triangles that come in pairs forming quads: stores 4 vertices per quad, a third less
  // memory and vertex work. Bind the shared quad index buffer before drawing (isIndexed). Falls back to
  // plain triangles with ray tracing (acceleration structures and hit shaders read those).
  static std::shared_ptr<ChunkMesh> createQuads(LveDevice &device, const std::vector<ChunkVertex> &triangles,
                                                UploadBatch &batch);
  // `quads` holds 4 vertices per quad (triangles 0,1,2 and 0,3,1) already.
  static std::shared_ptr<ChunkMesh> createFromQuads(LveDevice &device, const std::vector<ChunkVertex> &quads,
                                                    UploadBatch &batch);
  bool isIndexed() const { return indexed; }
  // Cutout layer: plants are stored last, from this vertex on, so far away they can be left out.
  void setPlantStart(uint32_t vertex) { firstPlant = vertex; }
  uint32_t plantStart() const { return std::min(firstPlant, vertexCount); }

  void setSections(const std::array<Section, SECTION_COUNT> &s) {
    sections = s;
    sectioned = true;
  }
  bool hasSections() const { return sectioned; }
  const std::array<Section, SECTION_COUNT> &getSections() const { return sections; }

  void bind(VkCommandBuffer commandBuffer) const;
  void draw(VkCommandBuffer commandBuffer) const { drawRange(commandBuffer, 0, vertexCount); }
  // Vertex numbers count 6 per quad, indexed or not.
  void drawRange(VkCommandBuffer commandBuffer, uint32_t firstVertex, uint32_t count) const {
    if (indexed)
      vkCmdDrawIndexed(commandBuffer, count, 1, firstVertex, 0, 0);
    else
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
  bool indexed = false;
  uint32_t firstPlant = UINT32_MAX;
};

} // namespace lve
