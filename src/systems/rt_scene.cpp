#include "rt_scene.hpp"

// std
#include <algorithm>
#include <cstring>
#include <stdexcept>

namespace lve {

namespace {
void fullBarrier(VkCommandBuffer cmd) {
  VkMemoryBarrier2 barrier{VK_STRUCTURE_TYPE_MEMORY_BARRIER_2};
  barrier.srcStageMask = VK_PIPELINE_STAGE_2_ALL_COMMANDS_BIT;
  barrier.srcAccessMask = VK_ACCESS_2_MEMORY_WRITE_BIT;
  barrier.dstStageMask = VK_PIPELINE_STAGE_2_ALL_COMMANDS_BIT;
  barrier.dstAccessMask = VK_ACCESS_2_MEMORY_READ_BIT | VK_ACCESS_2_MEMORY_WRITE_BIT;
  VkDependencyInfo dep{VK_STRUCTURE_TYPE_DEPENDENCY_INFO};
  dep.memoryBarrierCount = 1;
  dep.pMemoryBarriers = &barrier;
  vkCmdPipelineBarrier2(cmd, &dep);
}

VkDeviceSize alignUp(VkDeviceSize value, VkDeviceSize alignment) { return (value + alignment - 1) / alignment * alignment; }

// Per frame: at most this many BLAS builds / vertices, so streaming in a new area doesn't stall.
constexpr size_t MAX_BUILDS_PER_FRAME = 48;
constexpr size_t MAX_VERTICES_PER_FRAME = 6'000'000;
} // namespace

ChunkBlas::~ChunkBlas() {
  if (handle != VK_NULL_HANDLE)
    device.rt().destroy(device.device(), handle, nullptr);
}

RtScene::RtScene(LveDevice &device, LveDeletionQueue &deletionQueue, VkDescriptorImageInfo blockTextures)
    : lveDevice{device}, deletionQueue{deletionQueue} {
  constexpr auto STAGES = VK_SHADER_STAGE_COMPUTE_BIT | VK_SHADER_STAGE_FRAGMENT_BIT;
  layout = LveDescriptorSetLayout::Builder(device)
               .addBinding(0, VK_DESCRIPTOR_TYPE_ACCELERATION_STRUCTURE_KHR, STAGES)
               .addBinding(1, VK_DESCRIPTOR_TYPE_STORAGE_BUFFER, STAGES)
               .addBinding(2, VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, STAGES)
               .build();
  constexpr uint32_t FRAMES = LveSwapChain::MAX_FRAMES_IN_FLIGHT;
  pool = LveDescriptorPool::Builder(device)
             .setMaxSets(FRAMES)
             .addPoolSize(VK_DESCRIPTOR_TYPE_ACCELERATION_STRUCTURE_KHR, FRAMES)
             .addPoolSize(VK_DESCRIPTOR_TYPE_STORAGE_BUFFER, FRAMES)
             .addPoolSize(VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, FRAMES)
             .build();

  for (uint32_t i = 0; i < FRAMES; i++) {
    createTlas(tlases[i]);
    pool->allocateDescriptor(layout->getDescriptorSetLayout(), sets[i]);

    VkWriteDescriptorSetAccelerationStructureKHR asInfo{VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET_ACCELERATION_STRUCTURE_KHR};
    asInfo.accelerationStructureCount = 1;
    asInfo.pAccelerationStructures = &tlases[i].handle;
    VkDescriptorBufferInfo geometryInfo = tlases[i].geometry->descriptorInfo();
    std::array<VkWriteDescriptorSet, 3> writes{};
    for (auto &w : writes) {
      w.sType = VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET;
      w.dstSet = sets[i];
      w.descriptorCount = 1;
    }
    writes[0].pNext = &asInfo;
    writes[0].dstBinding = 0;
    writes[0].descriptorType = VK_DESCRIPTOR_TYPE_ACCELERATION_STRUCTURE_KHR;
    writes[1].dstBinding = 1;
    writes[1].descriptorType = VK_DESCRIPTOR_TYPE_STORAGE_BUFFER;
    writes[1].pBufferInfo = &geometryInfo;
    writes[2].dstBinding = 2;
    writes[2].descriptorType = VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER;
    writes[2].pImageInfo = &blockTextures;
    vkUpdateDescriptorSets(device.device(), static_cast<uint32_t>(writes.size()), writes.data(), 0, nullptr);
  }
}

RtScene::~RtScene() {
  for (auto &tlas : tlases)
    lveDevice.rt().destroy(lveDevice.device(), tlas.handle, nullptr);
}

void RtScene::createTlas(Tlas &tlas) {
  // Sized once for MAX_INSTANCES, so the handle (and descriptor) never changes.
  VkAccelerationStructureGeometryKHR geometry{VK_STRUCTURE_TYPE_ACCELERATION_STRUCTURE_GEOMETRY_KHR};
  geometry.geometryType = VK_GEOMETRY_TYPE_INSTANCES_KHR;
  geometry.geometry.instances = {VK_STRUCTURE_TYPE_ACCELERATION_STRUCTURE_GEOMETRY_INSTANCES_DATA_KHR};
  VkAccelerationStructureBuildGeometryInfoKHR build{VK_STRUCTURE_TYPE_ACCELERATION_STRUCTURE_BUILD_GEOMETRY_INFO_KHR};
  build.type = VK_ACCELERATION_STRUCTURE_TYPE_TOP_LEVEL_KHR;
  build.flags = VK_BUILD_ACCELERATION_STRUCTURE_PREFER_FAST_TRACE_BIT_KHR;
  build.geometryCount = 1;
  build.pGeometries = &geometry;
  VkAccelerationStructureBuildSizesInfoKHR sizes{VK_STRUCTURE_TYPE_ACCELERATION_STRUCTURE_BUILD_SIZES_INFO_KHR};
  lveDevice.rt().getBuildSizes(lveDevice.device(), VK_ACCELERATION_STRUCTURE_BUILD_TYPE_DEVICE_KHR, &build,
                               &MAX_INSTANCES, &sizes);

  tlas.buffer = std::make_unique<LveBuffer>(
      lveDevice, sizes.accelerationStructureSize, 1,
      VK_BUFFER_USAGE_ACCELERATION_STRUCTURE_STORAGE_BIT_KHR | VK_BUFFER_USAGE_SHADER_DEVICE_ADDRESS_BIT,
      VK_MEMORY_PROPERTY_DEVICE_LOCAL_BIT);
  tlas.scratch = std::make_unique<LveBuffer>(lveDevice, sizes.buildScratchSize, 1,
                                             VK_BUFFER_USAGE_STORAGE_BUFFER_BIT | VK_BUFFER_USAGE_SHADER_DEVICE_ADDRESS_BIT,
                                             VK_MEMORY_PROPERTY_DEVICE_LOCAL_BIT, 1, lveDevice.scratchAlignment());
  tlas.instances = std::make_unique<LveBuffer>(
      lveDevice, sizeof(VkAccelerationStructureInstanceKHR), MAX_INSTANCES,
      VK_BUFFER_USAGE_ACCELERATION_STRUCTURE_BUILD_INPUT_READ_ONLY_BIT_KHR | VK_BUFFER_USAGE_SHADER_DEVICE_ADDRESS_BIT,
      VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT | VK_MEMORY_PROPERTY_HOST_COHERENT_BIT, 1, 16);
  tlas.instances->map();
  tlas.geometry = std::make_unique<LveBuffer>(lveDevice, sizeof(uint64_t) * 4, MAX_INSTANCES,
                                              VK_BUFFER_USAGE_STORAGE_BUFFER_BIT,
                                              VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT | VK_MEMORY_PROPERTY_HOST_COHERENT_BIT);
  tlas.geometry->map();

  VkAccelerationStructureCreateInfoKHR create{VK_STRUCTURE_TYPE_ACCELERATION_STRUCTURE_CREATE_INFO_KHR};
  create.buffer = tlas.buffer->getBuffer();
  create.size = sizes.accelerationStructureSize;
  create.type = VK_ACCELERATION_STRUCTURE_TYPE_TOP_LEVEL_KHR;
  if (lveDevice.rt().create(lveDevice.device(), &create, nullptr, &tlas.handle) != VK_SUCCESS)
    throw std::runtime_error("failed to create TLAS");
}

void RtScene::buildBlases(VkCommandBuffer cmd, const std::vector<LveChunk *> &chunks) {
  struct Build {
    LveChunk *chunk;
    std::shared_ptr<ChunkBlas> blas;
    std::array<VkAccelerationStructureGeometryKHR, 3> geometries{};
    std::array<VkAccelerationStructureBuildRangeInfoKHR, 3> ranges{};
    VkAccelerationStructureBuildGeometryInfoKHR info{VK_STRUCTURE_TYPE_ACCELERATION_STRUCTURE_BUILD_GEOMETRY_INFO_KHR};
    VkDeviceSize scratchOffset = 0;
  };
  std::vector<Build> builds;
  builds.reserve(MAX_BUILDS_PER_FRAME);
  size_t vertices = 0;
  VkDeviceSize scratchTotal = 0;
  pending = 0;

  for (LveChunk *chunk : chunks) {
    if (chunk->rtBlasGeneration == chunk->modelGeneration)
      continue;
    if (builds.size() >= MAX_BUILDS_PER_FRAME || vertices >= MAX_VERTICES_PER_FRAME) {
      pending++;
      continue;
    }
    const auto solid = chunk->getModel(RenderLayer::Solid);
    const auto cutout = chunk->getModel(RenderLayer::Cutout);
    const auto translucent = chunk->getTranslucent().geometry;
    const bool hasTranslucent = translucent && translucent->blasIndices;
    chunk->rtBlasGeneration = chunk->modelGeneration;
    changed = true;
    if (!solid && !cutout && !hasTranslucent) {
      deletionQueue.retire(std::move(chunk->rtBlas)); // nothing to hit any more
      continue;
    }

    Build b{};
    b.chunk = chunk;
    b.blas = std::make_shared<ChunkBlas>(lveDevice);
    uint32_t maxPrimitives[3]{};
    struct Source {
      std::shared_ptr<ChunkMesh> mesh;
      uint32_t layer; // 0 solid, 1 cutout, 2 translucent
      std::shared_ptr<const TranslucentGeometry> owner;
    };
    for (const Source &source : {Source{solid, 0, nullptr}, Source{cutout, 1, nullptr},
                                 Source{hasTranslucent ? translucent->vertices : nullptr, 2, translucent}}) {
      if (!source.mesh)
        continue;
      const uint32_t index = b.blas->geometryCount++;
      b.blas->geometries[index] = source.owner ? std::shared_ptr<const void>(source.owner)
                                               : std::shared_ptr<const void>(source.mesh);
      b.blas->vertexAddresses[index] = source.mesh->deviceAddress();
      b.blas->layers |= source.layer << (2 * index);
      auto &g = b.geometries[index];
      g = {VK_STRUCTURE_TYPE_ACCELERATION_STRUCTURE_GEOMETRY_KHR};
      g.geometryType = VK_GEOMETRY_TYPE_TRIANGLES_KHR;
      g.flags = source.layer == 0 ? VK_GEOMETRY_OPAQUE_BIT_KHR : VK_GEOMETRY_NO_DUPLICATE_ANY_HIT_INVOCATION_BIT_KHR;
      auto &t = g.geometry.triangles;
      t = {VK_STRUCTURE_TYPE_ACCELERATION_STRUCTURE_GEOMETRY_TRIANGLES_DATA_KHR};
      t.vertexFormat = VK_FORMAT_R16G16B16A16_SFLOAT; // w (texture tile) is ignored
      t.vertexData.deviceAddress = source.mesh->deviceAddress();
      t.vertexStride = sizeof(ChunkVertex);
      t.maxVertex = source.mesh->getVertexCount() - 1;
      if (source.layer == 2) { // quads: 4 vertices, 2 triangles each
        t.indexType = VK_INDEX_TYPE_UINT32;
        t.indexData.deviceAddress = source.owner->blasIndices->deviceAddress();
        maxPrimitives[index] = source.mesh->getVertexCount() / 4 * 2;
      } else {
        t.indexType = VK_INDEX_TYPE_NONE_KHR;
        maxPrimitives[index] = source.mesh->getVertexCount() / 3;
      }
      b.ranges[index] = {maxPrimitives[index], 0, 0, 0};
      vertices += source.mesh->getVertexCount();
    }
    b.info.type = VK_ACCELERATION_STRUCTURE_TYPE_BOTTOM_LEVEL_KHR;
    b.info.flags = VK_BUILD_ACCELERATION_STRUCTURE_PREFER_FAST_TRACE_BIT_KHR;
    b.info.mode = VK_BUILD_ACCELERATION_STRUCTURE_MODE_BUILD_KHR;
    b.info.geometryCount = b.blas->geometryCount;
    b.info.pGeometries = b.geometries.data(); // re-pointed below (vector storage is stable now)

    VkAccelerationStructureBuildSizesInfoKHR sizes{VK_STRUCTURE_TYPE_ACCELERATION_STRUCTURE_BUILD_SIZES_INFO_KHR};
    lveDevice.rt().getBuildSizes(lveDevice.device(), VK_ACCELERATION_STRUCTURE_BUILD_TYPE_DEVICE_KHR, &b.info,
                                 maxPrimitives, &sizes);
    b.blas->buffer = std::make_unique<LveBuffer>(
        lveDevice, sizes.accelerationStructureSize, 1,
        VK_BUFFER_USAGE_ACCELERATION_STRUCTURE_STORAGE_BIT_KHR | VK_BUFFER_USAGE_SHADER_DEVICE_ADDRESS_BIT,
        VK_MEMORY_PROPERTY_DEVICE_LOCAL_BIT);
    VkAccelerationStructureCreateInfoKHR create{VK_STRUCTURE_TYPE_ACCELERATION_STRUCTURE_CREATE_INFO_KHR};
    create.buffer = b.blas->buffer->getBuffer();
    create.size = sizes.accelerationStructureSize;
    create.type = VK_ACCELERATION_STRUCTURE_TYPE_BOTTOM_LEVEL_KHR;
    if (lveDevice.rt().create(lveDevice.device(), &create, nullptr, &b.blas->handle) != VK_SUCCESS)
      throw std::runtime_error("failed to create BLAS");
    b.info.dstAccelerationStructure = b.blas->handle;
    b.scratchOffset = scratchTotal;
    scratchTotal += alignUp(sizes.buildScratchSize, lveDevice.scratchAlignment());
    builds.push_back(std::move(b));
  }
  if (builds.empty())
    return;

  // One scratch buffer for the whole batch; it lives until the GPU is done with this frame.
  auto scratch = std::make_shared<LveBuffer>(lveDevice, scratchTotal, 1,
                                             VK_BUFFER_USAGE_STORAGE_BUFFER_BIT | VK_BUFFER_USAGE_SHADER_DEVICE_ADDRESS_BIT,
                                             VK_MEMORY_PROPERTY_DEVICE_LOCAL_BIT, 1, lveDevice.scratchAlignment());
  const VkDeviceAddress scratchAddress = scratch->deviceAddress();
  std::vector<VkAccelerationStructureBuildGeometryInfoKHR> infos;
  std::vector<const VkAccelerationStructureBuildRangeInfoKHR *> ranges;
  for (Build &b : builds) {
    b.info.pGeometries = b.geometries.data();
    b.info.scratchData.deviceAddress = scratchAddress + b.scratchOffset;
    infos.push_back(b.info);
    ranges.push_back(b.ranges.data());
  }
  lveDevice.rt().cmdBuild(cmd, static_cast<uint32_t>(infos.size()), infos.data(), ranges.data());
  deletionQueue.retire(std::move(scratch));

  for (Build &b : builds) {
    VkAccelerationStructureDeviceAddressInfoKHR addressInfo{
        VK_STRUCTURE_TYPE_ACCELERATION_STRUCTURE_DEVICE_ADDRESS_INFO_KHR};
    addressInfo.accelerationStructure = b.blas->handle;
    b.blas->address = lveDevice.rt().getDeviceAddress(lveDevice.device(), &addressInfo);
    deletionQueue.retire(std::move(b.chunk->rtBlas)); // the previous one may still be traced
    b.chunk->rtBlas = std::move(b.blas);
  }
}

void RtScene::update(VkCommandBuffer cmd, int frameIndex, const std::vector<std::shared_ptr<LveChunk>> &chunks) {
  changed = false;
  fullBarrier(cmd); // vertex uploads -> BLAS build inputs

  // Nearest chunks first (the list is in grid order; sort by distance to its centre).
  std::vector<LveChunk *> order;
  order.reserve(chunks.size());
  for (const auto &chunk : chunks)
    order.push_back(chunk.get());
  if (!order.empty()) {
    const LveChunk *centre = order[order.size() / 2];
    auto distance = [&](const LveChunk *c) {
      const int dx = c->m_pos_x - centre->m_pos_x, dz = c->m_pos_z - centre->m_pos_z;
      return dx * dx + dz * dz;
    };
    std::stable_sort(order.begin(), order.end(),
                     [&](const LveChunk *a, const LveChunk *b) { return distance(a) < distance(b); });
  }
  buildBlases(cmd, order);
  fullBarrier(cmd); // BLAS builds -> TLAS build

  Tlas &tlas = tlases[frameIndex];
  auto *instanceData = static_cast<VkAccelerationStructureInstanceKHR *>(tlas.instances->getMappedMemory());
  auto *geometryData = static_cast<uint64_t *>(tlas.geometry->getMappedMemory());
  instances = 0;
  for (LveChunk *chunk : order) {
    if (!chunk->rtBlas || instances >= MAX_INSTANCES)
      continue;
    const ChunkBlas &blas = *chunk->rtBlas;
    VkAccelerationStructureInstanceKHR instance{};
    const glm::vec3 t = chunk->transform.translation;
    const float transform[3][4] = {{1.f, 0.f, 0.f, t.x}, {0.f, 1.f, 0.f, t.y}, {0.f, 0.f, 1.f, t.z}};
    std::memcpy(&instance.transform, transform, sizeof(transform));
    instance.instanceCustomIndex = instances;
    instance.mask = 0xFF;
    instance.instanceShaderBindingTableRecordOffset = 0;
    instance.flags = VK_GEOMETRY_INSTANCE_TRIANGLE_FACING_CULL_DISABLE_BIT_KHR;
    instance.accelerationStructureReference = blas.address;
    instanceData[instances] = instance;
    for (uint32_t g = 0; g < 3; g++)
      geometryData[instances * 4 + g] = blas.vertexAddresses[g];
    geometryData[instances * 4 + 3] = blas.layers;
    instances++;
  }

  VkAccelerationStructureGeometryKHR geometry{VK_STRUCTURE_TYPE_ACCELERATION_STRUCTURE_GEOMETRY_KHR};
  geometry.geometryType = VK_GEOMETRY_TYPE_INSTANCES_KHR;
  geometry.geometry.instances = {VK_STRUCTURE_TYPE_ACCELERATION_STRUCTURE_GEOMETRY_INSTANCES_DATA_KHR};
  geometry.geometry.instances.data.deviceAddress = tlas.instances->deviceAddress();
  VkAccelerationStructureBuildGeometryInfoKHR build{VK_STRUCTURE_TYPE_ACCELERATION_STRUCTURE_BUILD_GEOMETRY_INFO_KHR};
  build.type = VK_ACCELERATION_STRUCTURE_TYPE_TOP_LEVEL_KHR;
  build.flags = VK_BUILD_ACCELERATION_STRUCTURE_PREFER_FAST_TRACE_BIT_KHR;
  build.mode = VK_BUILD_ACCELERATION_STRUCTURE_MODE_BUILD_KHR;
  build.dstAccelerationStructure = tlas.handle;
  build.geometryCount = 1;
  build.pGeometries = &geometry;
  build.scratchData.deviceAddress = tlas.scratch->deviceAddress();
  VkAccelerationStructureBuildRangeInfoKHR range{instances, 0, 0, 0};
  const VkAccelerationStructureBuildRangeInfoKHR *rangePtr = &range;
  lveDevice.rt().cmdBuild(cmd, 1, &build, &rangePtr);
  fullBarrier(cmd); // TLAS build -> ray queries
}

} // namespace lve
