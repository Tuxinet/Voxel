#include "chunk_mesh.hpp"

#include "engine/lve_model.hpp"

// std
#include <cstddef>

namespace lve {

std::vector<VkVertexInputBindingDescription> ChunkVertex::bindingDescriptions() {
  return {{0, sizeof(ChunkVertex), VK_VERTEX_INPUT_RATE_VERTEX}};
}

std::vector<VkVertexInputAttributeDescription> ChunkVertex::attributeDescriptions() {
  return {
      {0, 0, VK_FORMAT_R16G16B16A16_SFLOAT, offsetof(ChunkVertex, position)},
      {1, 0, VK_FORMAT_R8G8B8A8_UINT, offsetof(ChunkVertex, normalUv)}, // normalUv, blockId, fluidDepth, ao
      {2, 0, VK_FORMAT_R8G8B8A8_UNORM, offsetof(ChunkVertex, light)},
      {3, 0, VK_FORMAT_R8G8B8A8_UNORM, offsetof(ChunkVertex, tint)},
  };
}

namespace {
// With ray tracing, chunk vertex buffers also feed BLAS builds and are read by shaders through
// their device address (hit shading).
VkBufferUsageFlags rayTracingUsage(LveDevice &device) {
  if (!device.rayTracingSupported())
    return 0;
  return VK_BUFFER_USAGE_SHADER_DEVICE_ADDRESS_BIT | VK_BUFFER_USAGE_ACCELERATION_STRUCTURE_BUILD_INPUT_READ_ONLY_BIT_KHR |
         VK_BUFFER_USAGE_STORAGE_BUFFER_BIT;
}
} // namespace

std::shared_ptr<ChunkMesh> ChunkMesh::create(LveDevice &device, const std::vector<ChunkVertex> &vertices,
                                             UploadBatch &batch) {
  auto mesh = std::make_shared<ChunkMesh>();
  mesh->vertexCount = static_cast<uint32_t>(vertices.size());
  mesh->buffer = LveModel::createDeviceBuffer(device, vertices.data(), sizeof(ChunkVertex), mesh->vertexCount,
                                              VK_BUFFER_USAGE_VERTEX_BUFFER_BIT | rayTracingUsage(device), &batch);
  return mesh;
}

void ChunkMesh::bind(VkCommandBuffer commandBuffer) const {
  VkBuffer buffers[] = {buffer->getBuffer()};
  VkDeviceSize offsets[] = {0};
  vkCmdBindVertexBuffers(commandBuffer, 0, 1, buffers, offsets);
}

} // namespace lve
