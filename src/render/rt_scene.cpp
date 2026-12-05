#include "rt_scene.hpp"

// std
#include <algorithm>
#include <cstdlib>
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
               .addBinding(3, VK_DESCRIPTOR_TYPE_STORAGE_BUFFER, STAGES)
               .build();
  constexpr uint32_t FRAMES = LveSwapChain::MAX_FRAMES_IN_FLIGHT;
  pool = LveDescriptorPool::Builder(device)
             .setMaxSets(FRAMES)
             .addPoolSize(VK_DESCRIPTOR_TYPE_ACCELERATION_STRUCTURE_KHR, FRAMES)
             .addPoolSize(VK_DESCRIPTOR_TYPE_STORAGE_BUFFER, 2 * FRAMES)
             .addPoolSize(VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, FRAMES)
             .build();

  for (uint32_t i = 0; i < FRAMES; i++) {
    createTlas(tlases[i]);
    pool->allocateDescriptor(layout->getDescriptorSetLayout(), sets[i]);

    VkWriteDescriptorSetAccelerationStructureKHR asInfo{VK_STRUCTURE_TYPE_WRITE_DESCRIPTOR_SET_ACCELERATION_STRUCTURE_KHR};
    asInfo.accelerationStructureCount = 1;
    asInfo.pAccelerationStructures = &tlases[i].handle;
    VkDescriptorBufferInfo geometryInfo = tlases[i].geometry->descriptorInfo();
    VkDescriptorBufferInfo emitterInfo = tlases[i].emitters->descriptorInfo();
    std::array<VkWriteDescriptorSet, 4> writes{};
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
    writes[3].dstBinding = 3;
    writes[3].descriptorType = VK_DESCRIPTOR_TYPE_STORAGE_BUFFER;
    writes[3].pBufferInfo = &emitterInfo;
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
  tlas.emitters = std::make_unique<LveBuffer>(lveDevice, sizeof(uint32_t), GRID_WORDS,
                                              VK_BUFFER_USAGE_STORAGE_BUFFER_BIT,
                                              VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT | VK_MEMORY_PROPERTY_HOST_COHERENT_BIT);
  tlas.emitters->map();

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
      if (source.layer == 2) { // non-fluid quads (glass/ice): 4 vertices, 2 triangles each
        t.indexType = VK_INDEX_TYPE_UINT32;
        t.indexData.deviceAddress = source.owner->blasIndices->deviceAddress();
        maxPrimitives[index] = source.owner->blasQuadCount * 2;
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

std::shared_ptr<ChunkBlas> RtScene::meshBlas(VkCommandBuffer cmd, const std::shared_ptr<ChunkMesh> &mesh) {
  if (auto it = entityBlases.find(mesh.get()); it != entityBlases.end())
    return it->second;
  auto blas = std::make_shared<ChunkBlas>(lveDevice);
  blas->geometries[0] = mesh;
  blas->vertexAddresses[0] = mesh->deviceAddress();
  blas->geometryCount = 1;
  VkAccelerationStructureGeometryKHR g{VK_STRUCTURE_TYPE_ACCELERATION_STRUCTURE_GEOMETRY_KHR};
  g.geometryType = VK_GEOMETRY_TYPE_TRIANGLES_KHR;
  g.flags = VK_GEOMETRY_OPAQUE_BIT_KHR;
  g.geometry.triangles = {VK_STRUCTURE_TYPE_ACCELERATION_STRUCTURE_GEOMETRY_TRIANGLES_DATA_KHR};
  g.geometry.triangles.vertexFormat = VK_FORMAT_R16G16B16A16_SFLOAT;
  g.geometry.triangles.vertexData.deviceAddress = mesh->deviceAddress();
  g.geometry.triangles.vertexStride = sizeof(ChunkVertex);
  g.geometry.triangles.maxVertex = mesh->getVertexCount() - 1;
  g.geometry.triangles.indexType = VK_INDEX_TYPE_NONE_KHR;
  const uint32_t primitives = mesh->getVertexCount() / 3;
  VkAccelerationStructureBuildGeometryInfoKHR info{VK_STRUCTURE_TYPE_ACCELERATION_STRUCTURE_BUILD_GEOMETRY_INFO_KHR};
  info.type = VK_ACCELERATION_STRUCTURE_TYPE_BOTTOM_LEVEL_KHR;
  info.flags = VK_BUILD_ACCELERATION_STRUCTURE_PREFER_FAST_TRACE_BIT_KHR;
  info.mode = VK_BUILD_ACCELERATION_STRUCTURE_MODE_BUILD_KHR;
  info.geometryCount = 1;
  info.pGeometries = &g;
  VkAccelerationStructureBuildSizesInfoKHR sizes{VK_STRUCTURE_TYPE_ACCELERATION_STRUCTURE_BUILD_SIZES_INFO_KHR};
  lveDevice.rt().getBuildSizes(lveDevice.device(), VK_ACCELERATION_STRUCTURE_BUILD_TYPE_DEVICE_KHR, &info, &primitives,
                               &sizes);
  blas->buffer = std::make_unique<LveBuffer>(
      lveDevice, sizes.accelerationStructureSize, 1,
      VK_BUFFER_USAGE_ACCELERATION_STRUCTURE_STORAGE_BIT_KHR | VK_BUFFER_USAGE_SHADER_DEVICE_ADDRESS_BIT,
      VK_MEMORY_PROPERTY_DEVICE_LOCAL_BIT);
  VkAccelerationStructureCreateInfoKHR create{VK_STRUCTURE_TYPE_ACCELERATION_STRUCTURE_CREATE_INFO_KHR};
  create.buffer = blas->buffer->getBuffer();
  create.size = sizes.accelerationStructureSize;
  create.type = VK_ACCELERATION_STRUCTURE_TYPE_BOTTOM_LEVEL_KHR;
  if (lveDevice.rt().create(lveDevice.device(), &create, nullptr, &blas->handle) != VK_SUCCESS)
    throw std::runtime_error("failed to create entity BLAS");
  auto scratch = std::make_shared<LveBuffer>(lveDevice, sizes.buildScratchSize, 1,
                                             VK_BUFFER_USAGE_STORAGE_BUFFER_BIT | VK_BUFFER_USAGE_SHADER_DEVICE_ADDRESS_BIT,
                                             VK_MEMORY_PROPERTY_DEVICE_LOCAL_BIT, 1, lveDevice.scratchAlignment());
  info.dstAccelerationStructure = blas->handle;
  info.scratchData.deviceAddress = scratch->deviceAddress();
  VkAccelerationStructureBuildRangeInfoKHR range{primitives, 0, 0, 0};
  const VkAccelerationStructureBuildRangeInfoKHR *rangePtr = &range;
  lveDevice.rt().cmdBuild(cmd, 1, &info, &rangePtr);
  deletionQueue.retire(std::move(scratch));
  VkAccelerationStructureDeviceAddressInfoKHR addressInfo{VK_STRUCTURE_TYPE_ACCELERATION_STRUCTURE_DEVICE_ADDRESS_INFO_KHR};
  addressInfo.accelerationStructure = blas->handle;
  blas->address = lveDevice.rt().getDeviceAddress(lveDevice.device(), &addressInfo);
  entityBlases[mesh.get()] = blas;
  return blas;
}

void RtScene::update(VkCommandBuffer cmd, int frameIndex, const std::vector<std::shared_ptr<LveChunk>> &chunks,
                     const std::vector<EntityInstance> &entities) {
  changed = false;

  // Only sort & build BLASes when at least one chunk has a newer mesh generation.
  bool anyPendingBlas = false;
  for (const auto &chunk : chunks) {
    if (chunk->rtBlasGeneration != chunk->modelGeneration) {
      anyPendingBlas = true;
      break;
    }
  }
  if (anyPendingBlas) {
    fullBarrier(cmd); // vertex uploads -> BLAS build inputs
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
  } else {
    pending = 0;
  }

  std::vector<std::shared_ptr<ChunkBlas>> entityBlas;
  entityBlas.reserve(entities.size());
  const size_t prevEntityBlasCount = entityBlases.size();
  for (const EntityInstance &e : entities)
    entityBlas.push_back(meshBlas(cmd, e.mesh));
  const bool newEntityBlas = entityBlases.size() != prevEntityBlasCount;

  buildLightGrid(chunks);
  Tlas &tlas = tlases[frameIndex];
  if (uploadedGridVersion[frameIndex] != lightGridVersion) {
    std::memcpy(tlas.emitters->getMappedMemory(), lightGrid.data(), lightGrid.size() * sizeof(uint32_t));
    uploadedGridVersion[frameIndex] = lightGridVersion;
  }

  // Fingerprint every chunk's BLAS address + every mob's transform. If this frame-in-flight slot's
  // TLAS already matches, skip the entire GPU TLAS rebuild and barriers (0.00 ms steady state).
  uint64_t sig = 1469598103934665603ull;
  auto mix64 = [&](uint64_t v) { sig = (sig ^ v) * 1099511628211ull; };
  mix64(chunks.size());
  for (const auto &chunk : chunks) {
    if (!chunk->rtBlas)
      continue;
    mix64(chunk->rtBlas->address);
    mix64(static_cast<uint64_t>(static_cast<uint32_t>(chunk->m_pos_x)) |
          (static_cast<uint64_t>(static_cast<uint32_t>(chunk->m_pos_z)) << 32));
  }
  mix64(entities.size());
  for (size_t i = 0; i < entities.size(); i++) {
    mix64(entityBlas[i]->address);
    const auto *words = reinterpret_cast<const uint32_t *>(&entities[i].model);
    for (int w = 0; w < 16; w++)
      mix64(words[w]);
  }
  if (sig == builtTlasSignature[frameIndex] && !newEntityBlas) {
    instances = builtInstanceCount[frameIndex];
    return;
  }

  if (changed || newEntityBlas)
    fullBarrier(cmd); // BLAS builds -> TLAS build

  auto *instanceData = static_cast<VkAccelerationStructureInstanceKHR *>(tlas.instances->getMappedMemory());
  auto *geometryData = static_cast<uint64_t *>(tlas.geometry->getMappedMemory());
  instances = 0;
  for (const auto &chunk : chunks) {
    if (!chunk->rtBlas || instances >= MAX_INSTANCES)
      continue;
    const ChunkBlas &blas = *chunk->rtBlas;
    VkAccelerationStructureInstanceKHR instance{};
    const glm::vec3 t = chunk->transform.translation;
    const float transform[3][4] = {{1.f, 0.f, 0.f, t.x}, {0.f, 1.f, 0.f, t.y}, {0.f, 0.f, 1.f, t.z}};
    std::memcpy(&instance.transform, transform, sizeof(transform));
    instance.instanceCustomIndex = instances;
    instance.mask = 0x01; // terrain
    instance.instanceShaderBindingTableRecordOffset = 0;
    instance.flags = VK_GEOMETRY_INSTANCE_TRIANGLE_FACING_CULL_DISABLE_BIT_KHR;
    instance.accelerationStructureReference = blas.address;
    instanceData[instances] = instance;
    for (uint32_t g = 0; g < 3; g++)
      geometryData[instances * 4 + g] = blas.vertexAddresses[g];
    geometryData[instances * 4 + 3] = blas.layers;
    instances++;
  }
  for (size_t i = 0; i < entities.size() && instances < MAX_INSTANCES; i++) {
    const glm::mat4 &m = entities[i].model;
    VkAccelerationStructureInstanceKHR instance{};
    for (int row = 0; row < 3; row++)
      for (int col = 0; col < 4; col++)
        instance.transform.matrix[row][col] = m[col][row];
    instance.instanceCustomIndex = instances;
    instance.mask = 0x02; // mobs (rt_common.glsl masks)
    instance.flags = VK_GEOMETRY_INSTANCE_TRIANGLE_FACING_CULL_DISABLE_BIT_KHR;
    instance.accelerationStructureReference = entityBlas[i]->address;
    instanceData[instances] = instance;
    geometryData[instances * 4 + 0] = entityBlas[i]->vertexAddresses[0];
    geometryData[instances * 4 + 1] = 0;
    geometryData[instances * 4 + 2] = 0;
    geometryData[instances * 4 + 3] = 3; // geometry 0 is a mob (rt_common.glsl)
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
  builtTlasSignature[frameIndex] = sig;
  builtInstanceCount[frameIndex] = instances;
}

void RtScene::buildLightGrid(const std::vector<std::shared_ptr<LveChunk>> &chunks) {
  if (chunks.empty())
    return;
  const LveChunk &centre = *chunks[chunks.size() / 2]; // the camera's chunk (grid order)
  std::vector<LveChunk *> region;
  uint64_t signature = 1469598103934665603ull;
  auto mix = [&](uint64_t v) { signature = (signature ^ v) * 1099511628211ull; };
  mix(static_cast<uint32_t>(centre.m_pos_x));
  mix(static_cast<uint32_t>(centre.m_pos_z));
  for (const auto &chunk : chunks) {
    if (std::abs(chunk->m_pos_x - centre.m_pos_x) > EMITTER_RADIUS ||
        std::abs(chunk->m_pos_z - centre.m_pos_z) > EMITTER_RADIUS)
      continue;
    region.push_back(chunk.get());
    mix(chunk->modelGeneration);
  }
  if (signature == lightGridSignature && !lightGrid.empty())
    return;
  lightGridSignature = signature;

  std::vector<glm::vec4> lights;
  for (LveChunk *chunk : region) {
    const auto list = chunk->getEmitters();
    if (!list)
      continue;
    const glm::vec3 origin = chunk->transform.translation;
    for (const glm::i16vec4 &e : *list)
      if (lights.size() < MAX_EMITTERS)
        lights.push_back(glm::vec4{origin + glm::vec3(e.x, e.y, e.z), static_cast<float>(e.w)});
  }

  // Grid over the region (blocks are centred on integers, so it starts half a block early).
  const glm::ivec3 gridOrigin{(centre.m_pos_x - EMITTER_RADIUS) * CHUNK_SIZE_X - 1, -1,
                              (centre.m_pos_z - EMITTER_RADIUS) * CHUNK_SIZE_Z - 1};
  const int spanXZ = (2 * EMITTER_RADIUS + 1) * CHUNK_SIZE_X + 2;
  const glm::ivec3 cells{(spanXZ + CELL - 1) / CELL, (CHUNK_SIZE_Y + 2 + CELL - 1) / CELL, (spanXZ + CELL - 1) / CELL};
  const size_t cellCount = static_cast<size_t>(cells.x) * cells.y * cells.z;
  auto cellIndex = [&](glm::ivec3 c) { return (static_cast<size_t>(c.x) * cells.y + c.y) * cells.z + c.z; };

  // Two passes (count, then fill) over the cells each light reaches.
  std::vector<uint32_t> counts(cellCount, 0);
  auto forEachCell = [&](const glm::vec4 &light, auto &&visit) {
    const glm::vec3 p = glm::vec3(light) - glm::vec3(gridOrigin);
    const glm::ivec3 lo = glm::max(glm::ivec3(glm::floor((p - LIGHT_RANGE) / static_cast<float>(CELL))), glm::ivec3(0));
    const glm::ivec3 hi =
        glm::min(glm::ivec3(glm::floor((p + LIGHT_RANGE) / static_cast<float>(CELL))), cells - glm::ivec3(1));
    for (int x = lo.x; x <= hi.x; x++)
      for (int y = lo.y; y <= hi.y; y++)
        for (int z = lo.z; z <= hi.z; z++) {
          const glm::vec3 boxLo = glm::vec3(x, y, z) * static_cast<float>(CELL);
          const glm::vec3 closest = glm::clamp(p, boxLo, boxLo + static_cast<float>(CELL));
          if (glm::dot(closest - p, closest - p) < LIGHT_RANGE * LIGHT_RANGE)
            visit(cellIndex({x, y, z}));
        }
  };
  for (const glm::vec4 &light : lights)
    forEachCell(light, [&](size_t cell) { counts[cell]++; });

  const size_t header = 8, cellsOffset = header, listOffset = cellsOffset + 2 * cellCount;
  size_t total = 0;
  for (uint32_t c : counts)
    total += c;
  size_t emitterOffset = listOffset + total;
  if (emitterOffset + 4 * lights.size() > GRID_WORDS) { // too dense: drop lights, keep it valid
    lights.clear();
    std::fill(counts.begin(), counts.end(), 0);
    total = 0;
    emitterOffset = listOffset;
  }
  lightGrid.assign(emitterOffset + 4 * lights.size(), 0);
  lightGrid[0] = static_cast<uint32_t>(gridOrigin.x);
  lightGrid[1] = static_cast<uint32_t>(gridOrigin.y);
  lightGrid[2] = static_cast<uint32_t>(gridOrigin.z);
  lightGrid[3] = static_cast<uint32_t>(cells.x);
  lightGrid[4] = static_cast<uint32_t>(cells.y);
  lightGrid[5] = static_cast<uint32_t>(cells.z);
  lightGrid[6] = static_cast<uint32_t>(emitterOffset);
  lightGrid[7] = static_cast<uint32_t>(lights.size());
  std::vector<uint32_t> cursor(cellCount);
  uint32_t start = static_cast<uint32_t>(listOffset);
  for (size_t c = 0; c < cellCount; c++) {
    lightGrid[cellsOffset + 2 * c] = start;
    lightGrid[cellsOffset + 2 * c + 1] = counts[c];
    cursor[c] = start;
    start += counts[c];
  }
  for (uint32_t i = 0; i < lights.size(); i++) {
    forEachCell(lights[i], [&](size_t cell) { lightGrid[cursor[cell]++] = i; });
    std::memcpy(&lightGrid[emitterOffset + 4 * i], &lights[i], sizeof(glm::vec4));
  }
  emitters = static_cast<uint32_t>(lights.size());
  lightGridVersion++;
}

} // namespace lve
