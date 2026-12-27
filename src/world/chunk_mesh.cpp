#include "chunk_mesh.hpp"

#include "engine/lve_model.hpp"

// std
#include <cassert>
#include <cstddef>
#include <cstring>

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

std::vector<uint32_t> ChunkMesh::quadIndices() {
  std::vector<uint32_t> indices;
  indices.reserve(static_cast<size_t>(MAX_INDEXED_QUADS) * 6);
  for (uint32_t quad = 0; quad < MAX_INDEXED_QUADS; quad++)
    for (uint32_t i : {0u, 1u, 2u, 0u, 3u, 1u})
      indices.push_back(quad * 4 + i);
  return indices;
}

std::shared_ptr<ChunkMesh> ChunkMesh::createFromQuads(LveDevice &device, const std::vector<ChunkVertex> &quads,
                                                      UploadBatch &batch) {
  assert(quads.size() / 4 <= MAX_INDEXED_QUADS);
  auto mesh = create(device, quads, batch);
  mesh->vertexCount = static_cast<uint32_t>(quads.size() / 4 * 6);
  mesh->indexed = true;
  return mesh;
}

std::shared_ptr<ChunkMesh> ChunkMesh::createQuads(LveDevice &device, const std::vector<ChunkVertex> &triangles,
                                                  UploadBatch &batch) {
  if (device.rayTracingSupported() || triangles.size() % 6 != 0 || triangles.size() / 6 > MAX_INDEXED_QUADS)
    return create(device, triangles, batch);
  auto same = [](const ChunkVertex &a, const ChunkVertex &b) { return std::memcmp(&a, &b, sizeof(ChunkVertex)) == 0; };
  std::vector<ChunkVertex> quads;
  quads.reserve(triangles.size() / 6 * 4);
  for (size_t i = 0; i < triangles.size(); i += 6) {
    // Find the diagonal (the edge both triangles share) and make it vertices 0-1.
    const ChunkVertex *v = &triangles[i];
    if (same(v[0], v[3]) && same(v[1], v[5]))
      quads.insert(quads.end(), {v[0], v[1], v[2], v[4]});
    else if (same(v[0], v[3]) && same(v[2], v[4]))
      quads.insert(quads.end(), {v[2], v[0], v[1], v[5]});
    else
      return create(device, triangles, batch); // not quads after all
  }
  return createFromQuads(device, quads, batch);
}

void ChunkMesh::bind(VkCommandBuffer commandBuffer) const {
  VkBuffer buffers[] = {buffer->getBuffer()};
  VkDeviceSize offsets[] = {0};
  vkCmdBindVertexBuffers(commandBuffer, 0, 1, buffers, offsets);
}

} // namespace lve
