#include "rt_scene.hpp"

#include <iostream>

// std
#include <algorithm>
#include <cstdlib>
#include <chrono>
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

// Per frame: at most this many BLAS builds / vertices / scratch bytes, so streaming into a
// dense city doesn't stall or exhaust VRAM with a giant transient scratch buffer.
constexpr size_t MAX_BUILDS_PER_FRAME = 32;
constexpr size_t MAX_VERTICES_PER_FRAME = 2'000'000;
constexpr VkDeviceSize MAX_SCRATCH_PER_FRAME = 64ull * 1024 * 1024;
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
  if (lightGridJob.valid())
    lightGridJob.wait();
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
    if (builds.size() >= MAX_BUILDS_PER_FRAME ||
        (!builds.empty() && (vertices >= MAX_VERTICES_PER_FRAME || scratchTotal >= MAX_SCRATCH_PER_FRAME))) {
      pending++;
      continue;
    }
    const auto solid = chunk->getModel(RenderLayer::Solid);
    const auto cutout = chunk->getModel(RenderLayer::Cutout);
    const auto translucent = chunk->getTranslucent().geometry;
    const bool hasTranslucent = translucent && translucent->blasIndices;
    const uint64_t previousGeneration = chunk->rtBlasGeneration;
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
    try {
      b.blas->buffer = std::make_unique<LveBuffer>(
          lveDevice, sizes.accelerationStructureSize, 1,
          VK_BUFFER_USAGE_ACCELERATION_STRUCTURE_STORAGE_BIT_KHR | VK_BUFFER_USAGE_SHADER_DEVICE_ADDRESS_BIT,
          VK_MEMORY_PROPERTY_DEVICE_LOCAL_BIT);
    } catch (const std::exception &e) {
      // Out of memory (or similar): keep the old BLAS, retry on a later frame instead of crashing.
      chunk->rtBlasGeneration = previousGeneration;
      pending++;
      static int reported = 0;
      if (reported++ < 3)
        std::cerr << "RtScene: BLAS allocation failed, retrying later: " << e.what() << std::endl;
      break;
    }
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
  std::shared_ptr<LveBuffer> scratch;
  try {
    scratch = std::make_shared<LveBuffer>(lveDevice, scratchTotal, 1,
                                          VK_BUFFER_USAGE_STORAGE_BUFFER_BIT | VK_BUFFER_USAGE_SHADER_DEVICE_ADDRESS_BIT,
                                          VK_MEMORY_PROPERTY_DEVICE_LOCAL_BIT, 1, lveDevice.scratchAlignment());
  } catch (const std::exception &e) {
    for (Build &b : builds)
      b.chunk->rtBlasGeneration = 0; // rebuild later (the new BLASes were never used)
    static int reported = 0;
    if (reported++ < 3)
      std::cerr << "RtScene: scratch allocation failed, retrying later: " << e.what() << std::endl;
    return;
  }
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
    // `chunks` is already sorted closest-first by LveWorld::getChunksAroundPosition.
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
  // Swap in a finished background build.
  if (lightGridJob.valid() && lightGridJob.wait_for(std::chrono::seconds(0)) == std::future_status::ready) {
    LightGridBuild build = lightGridJob.get();
    lightGrid = std::move(build.words);
    emitters = build.lights;
    lightGridVersion++;
  }
  if (chunks.empty())
    return;
  const LveChunk &centre = *chunks.front(); // the camera's chunk (closest-first order)

  // Cheap per-frame signature: the camera chunk, the loaded extent and each chunk's emitter list
  // (immutable, replaced on every remesh). Streaming changes it constantly while flying, so
  // rebuilds run on a worker, one at a time and at most every LIGHT_GRID_INTERVAL; until one
  // lands the previous grid stays in use.
  struct Source {
    const LveChunk *chunk;
    std::shared_ptr<const LveChunk::Emitters> list;
  };
  std::vector<Source> sources;
  glm::ivec2 minChunk{centre.m_pos_x, centre.m_pos_z}, maxChunk = minChunk;
  uint64_t signature = 1469598103934665603ull;
  auto mix = [&](uint64_t v) { signature = (signature ^ v) * 1099511628211ull; };
  mix(static_cast<uint32_t>(centre.m_pos_x));
  mix(static_cast<uint32_t>(centre.m_pos_z));
  for (const auto &chunk : chunks) {
    minChunk = glm::min(minChunk, glm::ivec2{chunk->m_pos_x, chunk->m_pos_z});
    maxChunk = glm::max(maxChunk, glm::ivec2{chunk->m_pos_x, chunk->m_pos_z});
    auto list = chunk->getEmitters();
    if (!list || list->empty())
      continue;
    mix(static_cast<uint32_t>(chunk->m_pos_x));
    mix(static_cast<uint32_t>(chunk->m_pos_z));
    mix(reinterpret_cast<uintptr_t>(list.get()));
    mix(list->size());
    sources.push_back({chunk.get(), std::move(list)});
  }
  mix(static_cast<uint32_t>(minChunk.x));
  mix(static_cast<uint32_t>(minChunk.y));
  mix(static_cast<uint32_t>(maxChunk.x));
  mix(static_cast<uint32_t>(maxChunk.y));
  if (signature == lightGridSignature || lightGridJob.valid())
    return; // up to date or being built (a change meanwhile is picked up after it lands)
  const bool first = lightGrid.empty();
  const auto now = std::chrono::steady_clock::now();
  if (!first && now - lastLightGridStart < LIGHT_GRID_INTERVAL)
    return;
  lightGridSignature = signature;
  lastLightGridStart = now;

  // Lights: every exposed emitter within NEAR_EMITTER_RADIUS chunks (caves included, you can see
  // into them up close), beyond that only emitters under open sky, out to the render distance.
  std::vector<glm::vec4> lights;
  for (const Source &source : sources) {
    const bool near = std::abs(source.chunk->m_pos_x - centre.m_pos_x) <= NEAR_EMITTER_RADIUS &&
                      std::abs(source.chunk->m_pos_z - centre.m_pos_z) <= NEAR_EMITTER_RADIUS;
    const glm::vec3 origin = source.chunk->transform.translation;
    for (const glm::i16vec4 &e : *source.list) {
      if (lights.size() >= MAX_EMITTERS)
        break;
      if (near || LveChunk::emitterSeesSky(e))
        lights.push_back(
            glm::vec4{origin + glm::vec3(e.x, e.y, e.z), static_cast<float>(LveChunk::emitterBlock(e))});
    }
  }

  if (first) { // nothing to show yet: build it right away
    lightGrid = packLightGrid(lights, minChunk, maxChunk);
    emitters = static_cast<uint32_t>(lights.size());
    lightGridVersion++;
    return;
  }
  lightGridJob = std::async(std::launch::async, [lights = std::move(lights), minChunk, maxChunk]() mutable {
    LightGridBuild build;
    build.words = packLightGrid(lights, minChunk, maxChunk);
    build.lights = static_cast<uint32_t>(lights.size());
    return build;
  });
}

std::vector<uint32_t> RtScene::packLightGrid(std::vector<glm::vec4> &lights, glm::ivec2 minChunk,
                                             glm::ivec2 maxChunk) {

  // Sparse grid over the loaded area (+ LIGHT_RANGE; blocks are centred on integers, so it starts
  // half a block early): a table of COLUMN_CELLS x COLUMN_CELLS-cell columns, each 0 (no light
  // reaches it) or the offset of its full-height block of cells. Layout in rt_common.glsl.
  const int pad = static_cast<int>(LIGHT_RANGE);
  const glm::ivec3 gridOrigin{minChunk.x * CHUNK_SIZE_X - 1 - pad, -1, minChunk.y * CHUNK_SIZE_Z - 1 - pad};
  const int columnBlocks = COLUMN_CELLS * CELL;
  const glm::ivec2 columns{((maxChunk.x - minChunk.x + 1) * CHUNK_SIZE_X + 2 + 2 * pad + columnBlocks - 1) / columnBlocks,
                           ((maxChunk.y - minChunk.y + 1) * CHUNK_SIZE_Z + 2 + 2 * pad + columnBlocks - 1) / columnBlocks};
  const int cellsY = (CHUNK_SIZE_Y + 2 + CELL - 1) / CELL;
  const glm::ivec3 cellDims{columns.x * COLUMN_CELLS, cellsY, columns.y * COLUMN_CELLS};
  const size_t cellsPerColumn = static_cast<size_t>(COLUMN_CELLS) * cellsY * COLUMN_CELLS;
  const size_t header = 8, tableOffset = header, blocksOffset = tableOffset + static_cast<size_t>(columns.x) * columns.y;
  auto columnOf = [&](glm::ivec3 c) { return static_cast<size_t>(c.x / COLUMN_CELLS) * columns.y + c.z / COLUMN_CELLS; };
  auto cellInColumn = [&](glm::ivec3 c) {
    return (static_cast<size_t>(c.x % COLUMN_CELLS) * cellsY + c.y) * COLUMN_CELLS + c.z % COLUMN_CELLS;
  };

  auto forEachCell = [&](const glm::vec4 &light, auto &&visit) {
    const glm::vec3 p = glm::vec3(light) - glm::vec3(gridOrigin);
    const glm::ivec3 lo = glm::max(glm::ivec3(glm::floor((p - LIGHT_RANGE) / static_cast<float>(CELL))), glm::ivec3(0));
    const glm::ivec3 hi =
        glm::min(glm::ivec3(glm::floor((p + LIGHT_RANGE) / static_cast<float>(CELL))), cellDims - glm::ivec3(1));
    for (int x = lo.x; x <= hi.x; x++)
      for (int y = lo.y; y <= hi.y; y++)
        for (int z = lo.z; z <= hi.z; z++) {
          const glm::vec3 boxLo = glm::vec3(x, y, z) * static_cast<float>(CELL);
          const glm::vec3 closest = glm::clamp(p, boxLo, boxLo + static_cast<float>(CELL));
          if (glm::dot(closest - p, closest - p) < LIGHT_RANGE * LIGHT_RANGE)
            visit(glm::ivec3{x, y, z});
        }
  };

  // Pass 1: allocate columns and count, keeping only as many (nearest-first) lights as fit.
  std::vector<int32_t> columnBlock(static_cast<size_t>(columns.x) * columns.y, -1);
  std::vector<uint32_t> counts;
  size_t usedColumns = 0, total = 0, kept = 0;
  std::vector<glm::ivec3> lightCells;
  std::vector<size_t> newColumns;
  for (; kept < lights.size(); kept++) {
    lightCells.clear();
    newColumns.clear();
    forEachCell(lights[kept], [&](glm::ivec3 c) {
      lightCells.push_back(c);
      const size_t col = columnOf(c);
      if (columnBlock[col] < 0 && std::find(newColumns.begin(), newColumns.end(), col) == newColumns.end())
        newColumns.push_back(col);
    });
    const size_t words = blocksOffset + (usedColumns + newColumns.size()) * 2 * cellsPerColumn + total +
                         lightCells.size() + 4 * (kept + 1);
    if (words > GRID_WORDS)
      break;
    for (size_t col : newColumns)
      columnBlock[col] = static_cast<int32_t>(usedColumns++);
    counts.resize(usedColumns * cellsPerColumn, 0);
    for (const glm::ivec3 &c : lightCells)
      counts[columnBlock[columnOf(c)] * cellsPerColumn + cellInColumn(c)]++;
    total += lightCells.size();
  }
  lights.resize(kept);

  // Pass 2: write header, column table, cell (start, count) blocks, index lists, emitters.
  const size_t listOffset = blocksOffset + usedColumns * 2 * cellsPerColumn;
  const size_t emitterOffset = listOffset + total;
  std::vector<uint32_t> grid;
  grid.assign(emitterOffset + 4 * lights.size(), 0);
  grid[0] = static_cast<uint32_t>(gridOrigin.x);
  grid[1] = static_cast<uint32_t>(gridOrigin.y);
  grid[2] = static_cast<uint32_t>(gridOrigin.z);
  grid[3] = static_cast<uint32_t>(columns.x);
  grid[4] = static_cast<uint32_t>(cellsY);
  grid[5] = static_cast<uint32_t>(columns.y);
  grid[6] = static_cast<uint32_t>(emitterOffset);
  grid[7] = static_cast<uint32_t>(lights.size());
  for (size_t col = 0; col < columnBlock.size(); col++)
    if (columnBlock[col] >= 0)
      grid[tableOffset + col] = static_cast<uint32_t>(blocksOffset + columnBlock[col] * 2 * cellsPerColumn);
  std::vector<uint32_t> cursor(counts.size());
  uint32_t start = static_cast<uint32_t>(listOffset);
  for (size_t c = 0; c < counts.size(); c++) {
    grid[blocksOffset + 2 * c] = start;
    grid[blocksOffset + 2 * c + 1] = counts[c];
    cursor[c] = start;
    start += counts[c];
  }
  for (uint32_t i = 0; i < lights.size(); i++) {
    forEachCell(lights[i], [&](glm::ivec3 c) {
      grid[cursor[columnBlock[columnOf(c)] * cellsPerColumn + cellInColumn(c)]++] = i;
    });
    std::memcpy(&grid[emitterOffset + 4 * i], &lights[i], sizeof(glm::vec4));
  }
  return grid;
}

} // namespace lve
