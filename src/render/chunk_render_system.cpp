#include "chunk_render_system.hpp"
#include "deferred_renderer.hpp"
#include "engine/lve_model.hpp"
#include "shadow_maps.hpp"
#include <cstddef>
#include <vulkan/vulkan_core.h>

// libs
#define GLM_FORCE_RADIANS
#define GLM_FORCE_DEPTH_ZERO_TO_ONE
#include <glm/glm.hpp>
#include <glm/gtc/constants.hpp>

// std
#include <algorithm>
#include <array>
#include <cstdlib>
#include <iostream>
#include <stdexcept>
#include <thread>

namespace lve {

// Translucent layer: final = colour + background * transmittance, with the transmittance from
// the fragment shader's second output (dual-source blending), so glass filters by colour.
static void enableTransmittanceBlending(PipelineConfigInfo &config) {
  auto &b = config.colorBlendAttachment;
  b.blendEnable = VK_TRUE;
  b.colorWriteMask = VK_COLOR_COMPONENT_R_BIT | VK_COLOR_COMPONENT_G_BIT | VK_COLOR_COMPONENT_B_BIT |
                     VK_COLOR_COMPONENT_A_BIT;
  b.srcColorBlendFactor = VK_BLEND_FACTOR_ONE;
  b.dstColorBlendFactor = VK_BLEND_FACTOR_SRC1_COLOR;
  b.colorBlendOp = VK_BLEND_OP_ADD;
  b.srcAlphaBlendFactor = VK_BLEND_FACTOR_ONE;
  b.dstAlphaBlendFactor = VK_BLEND_FACTOR_ZERO;
  b.alphaBlendOp = VK_BLEND_OP_ADD;
}

// Push constants of the chunk/mob pipelines (192 bytes): model matrix, normal matrix (mobs use
// its spare columns for light/tint) and last frame's model matrix (motion vectors).
struct SimplePushConstantData {
  glm::mat4 modelMatrix{1.f};
  glm::mat4 normalMatrix{1.f};
  glm::mat4 previousModelMatrix{1.f};
};

ChunkRenderSystem::ChunkRenderSystem(LveDevice &device, VkDescriptorSetLayout globalSetLayout,
                                     VkDescriptorSetLayout textureSetLayout, VkDescriptorSet textureSet,
                                     VkDescriptorSetLayout rtSceneSetLayout)
    : lveDevice{device}, textureSet{textureSet}, pool(6) {
  createMaterials();
  createPipelineLayout(globalSetLayout, textureSetLayout);
  createPipelines();
  const std::vector<uint32_t> indices = ChunkMesh::quadIndices();
  quadIndexBuffer = LveModel::createIndexBuffer(device, indices, nullptr);
  if (rtSceneSetLayout != VK_NULL_HANDLE) {
    VkPushConstantRange range{VK_SHADER_STAGE_VERTEX_BIT | VK_SHADER_STAGE_FRAGMENT_BIT, 0,
                              sizeof(SimplePushConstantData)};
    VkDescriptorSetLayout layouts[] = {globalSetLayout, textureSetLayout, materialSetLayout->getDescriptorSetLayout(),
                                       rtSceneSetLayout};
    VkPipelineLayoutCreateInfo info{VK_STRUCTURE_TYPE_PIPELINE_LAYOUT_CREATE_INFO};
    info.setLayoutCount = 4;
    info.pSetLayouts = layouts;
    info.pushConstantRangeCount = 1;
    info.pPushConstantRanges = &range;
    if (vkCreatePipelineLayout(device.device(), &info, nullptr, &rtPipelineLayout) != VK_SUCCESS)
      throw std::runtime_error("failed to create pipeline layout!");
    PipelineConfigInfo config{};
    LvePipeline::defaultPipelineConfigInfo(config);
  config.depthStencilInfo.depthCompareOp = VK_COMPARE_OP_GREATER; // reversed depth
    enableTransmittanceBlending(config);
    config.depthStencilInfo.depthWriteEnable = VK_FALSE;
    config.colorFormats = {DeferredRenderer::HDR_FORMAT};
    config.depthFormat = DeferredRenderer::DEPTH_FORMAT;
    config.pipelineLayout = rtPipelineLayout;
    config.bindingDescriptions = ChunkVertex::bindingDescriptions();
    config.attributeDescriptions = ChunkVertex::attributeDescriptions();
    translucentRtPipeline = std::make_unique<LvePipeline>(device, "shaders/chunk.vert.spv",
                                                          "shaders/chunk_translucent_rt.frag.spv", config);
  }
}

namespace {
// std430 layout of `Material` in chunk shaders.
struct GpuMaterial {
  glm::vec4 emission; // rgb: emitted radiance as a multiple of the albedo, w: fluid absorption per block
  glm::vec4 params;   // x: animation frames, y: ms per frame, z: 1 = not a full cube, w: 1 = stained glass
  glm::vec4 light;    // rgb: light emitted as a point light (lightEmission / 15), RT block light
};
} // namespace

void ChunkRenderSystem::createMaterials() {
  std::vector<GpuMaterial> materials(static_cast<size_t>(BlockState::BLOCK_STATE_COUNT));
  for (size_t i = 0; i < materials.size(); i++) {
    const BlockProperties &p = blockProperties(static_cast<BlockState>(i));
    materials[i].emission = glm::vec4{p.emission, p.absorption};
    materials[i].params = glm::vec4{static_cast<float>(p.side.frames), static_cast<float>(p.side.frameMs),
                                    p.shape == BlockShape::Cube ? 0.f : 1.f, p.stained ? 1.f : 0.f};
    materials[i].light =
        glm::vec4{glm::vec3(p.lightEmission) / 15.f, p.shape == BlockShape::Cross ? 1.f : 0.f};
  }
  materialBuffer = std::make_unique<LveBuffer>(lveDevice, sizeof(GpuMaterial), static_cast<uint32_t>(materials.size()),
                                               VK_BUFFER_USAGE_STORAGE_BUFFER_BIT,
                                               VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT | VK_MEMORY_PROPERTY_HOST_COHERENT_BIT);
  materialBuffer->map();
  materialBuffer->writeToBuffer(materials.data());

  materialSetLayout = LveDescriptorSetLayout::Builder(lveDevice)
                          .addBinding(0, VK_DESCRIPTOR_TYPE_STORAGE_BUFFER,
                                      VK_SHADER_STAGE_VERTEX_BIT | VK_SHADER_STAGE_FRAGMENT_BIT |
                                          VK_SHADER_STAGE_COMPUTE_BIT)
                          .build();
  materialPool = LveDescriptorPool::Builder(lveDevice)
                     .setMaxSets(1)
                     .addPoolSize(VK_DESCRIPTOR_TYPE_STORAGE_BUFFER, 1)
                     .build();
  auto info = materialBuffer->descriptorInfo();
  LveDescriptorWriter(*materialSetLayout, *materialPool).writeBuffer(0, &info).build(materialSet);
}

ChunkRenderSystem::~ChunkRenderSystem() {
  stopMeshing();
  translucentRtPipeline.reset();
  vkDestroyPipelineLayout(lveDevice.device(), rtPipelineLayout, nullptr);
  vkDestroyPipelineLayout(lveDevice.device(), pipelineLayout, nullptr);
}

void ChunkRenderSystem::stopMeshing() { pool.shutdown(); }

void ChunkRenderSystem::createPipelineLayout(VkDescriptorSetLayout globalSetLayout,
                                             VkDescriptorSetLayout textureSetLayout) {
  VkPushConstantRange pushConstantRange{};
  pushConstantRange.stageFlags = VK_SHADER_STAGE_VERTEX_BIT | VK_SHADER_STAGE_FRAGMENT_BIT;
  pushConstantRange.offset = 0;
  pushConstantRange.size = sizeof(SimplePushConstantData);

  // set 0: global UBO, set 1: block textures, set 2: block materials
  std::vector<VkDescriptorSetLayout> descriptorSetLayouts{globalSetLayout, textureSetLayout,
                                                          materialSetLayout->getDescriptorSetLayout()};

  VkPipelineLayoutCreateInfo pipelineLayoutInfo{};
  pipelineLayoutInfo.sType = VK_STRUCTURE_TYPE_PIPELINE_LAYOUT_CREATE_INFO;
  pipelineLayoutInfo.setLayoutCount = static_cast<uint32_t>(descriptorSetLayouts.size());
  pipelineLayoutInfo.pSetLayouts = descriptorSetLayouts.data();
  pipelineLayoutInfo.pushConstantRangeCount = 1;
  pipelineLayoutInfo.pPushConstantRanges = &pushConstantRange;

  if (vkCreatePipelineLayout(lveDevice.device(), &pipelineLayoutInfo, nullptr, &pipelineLayout) != VK_SUCCESS) {
    throw std::runtime_error("failed to create pipeline layout!");
  }
}

void ChunkRenderSystem::createPipelines() {
  assert(pipelineLayout != nullptr && "Cannot create pipeline before pipeline layout");

  PipelineConfigInfo solidConfig{};
  LvePipeline::defaultPipelineConfigInfo(solidConfig);
  solidConfig.depthStencilInfo.depthCompareOp = VK_COMPARE_OP_GREATER; // reversed depth
  solidConfig.rasterizationInfo.cullMode = VK_CULL_MODE_BACK_BIT;
  solidConfig.rasterizationInfo.frontFace = VK_FRONT_FACE_COUNTER_CLOCKWISE;
  solidConfig.colorFormats = DeferredRenderer::gBufferFormats();
  solidConfig.colorBlendAttachments = DeferredRenderer::gBufferBlend(lveDevice);
  solidConfig.depthFormat = DeferredRenderer::DEPTH_FORMAT;
  solidConfig.pipelineLayout = pipelineLayout;
  solidConfig.bindingDescriptions = ChunkVertex::bindingDescriptions();
  solidConfig.attributeDescriptions = ChunkVertex::attributeDescriptions();
  solidPipeline =
      std::make_unique<LvePipeline>(lveDevice, "shaders/chunk.vert.spv", "shaders/chunk_gbuffer.frag.spv", solidConfig);

  // Cutout: same as solid, but the fragment shader alpha-tests (specialization constant 0).
  static const VkBool32 alphaTest = VK_TRUE;
  static const VkSpecializationMapEntry alphaTestEntry{0, 0, sizeof(VkBool32)};
  static const VkSpecializationInfo alphaTestInfo{1, &alphaTestEntry, sizeof(VkBool32), &alphaTest};
  PipelineConfigInfo cutoutConfig{};
  LvePipeline::defaultPipelineConfigInfo(cutoutConfig);
  cutoutConfig.depthStencilInfo.depthCompareOp = VK_COMPARE_OP_GREATER; // reversed depth
  cutoutConfig.colorFormats = DeferredRenderer::gBufferFormats();
  cutoutConfig.colorBlendAttachments = DeferredRenderer::gBufferBlend(lveDevice);
  cutoutConfig.depthFormat = DeferredRenderer::DEPTH_FORMAT;
  cutoutConfig.pipelineLayout = pipelineLayout;
  cutoutConfig.bindingDescriptions = ChunkVertex::bindingDescriptions();
  cutoutConfig.attributeDescriptions = ChunkVertex::attributeDescriptions();
  cutoutConfig.fragmentSpecialization = &alphaTestInfo;
  cutoutPipeline =
      std::make_unique<LvePipeline>(lveDevice, "shaders/chunk.vert.spv", "shaders/chunk_gbuffer.frag.spv", cutoutConfig);

  // Translucent: blend over what's already drawn; depth-test against opaque geometry but
  // don't write depth, so translucent surfaces never hide each other or what's behind them.
  PipelineConfigInfo translucentConfig{};
  LvePipeline::defaultPipelineConfigInfo(translucentConfig);
  translucentConfig.depthStencilInfo.depthCompareOp = VK_COMPARE_OP_GREATER; // reversed depth
  enableTransmittanceBlending(translucentConfig);
  translucentConfig.depthStencilInfo.depthWriteEnable = VK_FALSE;
  translucentConfig.colorFormats = {DeferredRenderer::HDR_FORMAT};
  translucentConfig.depthFormat = DeferredRenderer::DEPTH_FORMAT;
  translucentConfig.pipelineLayout = pipelineLayout;
  translucentConfig.bindingDescriptions = ChunkVertex::bindingDescriptions();
  translucentConfig.attributeDescriptions = ChunkVertex::attributeDescriptions();
  translucentPipeline =
      std::make_unique<LvePipeline>(lveDevice, "shaders/chunk.vert.spv", "shaders/chunk_translucent.frag.spv",
                                    translucentConfig);

  // Mobs: same G-buffer output, rotated normals (mob.vert).
  PipelineConfigInfo entityConfig{};
  LvePipeline::defaultPipelineConfigInfo(entityConfig);
  entityConfig.depthStencilInfo.depthCompareOp = VK_COMPARE_OP_GREATER; // reversed depth
  entityConfig.colorFormats = DeferredRenderer::gBufferFormats();
  entityConfig.colorBlendAttachments = DeferredRenderer::gBufferBlend(lveDevice);
  entityConfig.depthFormat = DeferredRenderer::DEPTH_FORMAT;
  entityConfig.pipelineLayout = pipelineLayout;
  entityConfig.bindingDescriptions = ChunkVertex::bindingDescriptions();
  entityConfig.attributeDescriptions = ChunkVertex::attributeDescriptions();
  entityPipeline =
      std::make_unique<LvePipeline>(lveDevice, "shaders/mob.vert.spv", "shaders/chunk_gbuffer.frag.spv", entityConfig);

  // Shadow casters: depth only, slope-scaled bias against acne, depth clamp so casters
  // between the light and the cascade's near plane still land in the map.
  PipelineConfigInfo shadowConfig{};
  LvePipeline::defaultPipelineConfigInfo(shadowConfig);
  shadowConfig.pipelineLayout = pipelineLayout;
  shadowConfig.bindingDescriptions = ChunkVertex::bindingDescriptions();
  shadowConfig.attributeDescriptions = ChunkVertex::attributeDescriptions();
  shadowConfig.depthFormat = ShadowMaps::FORMAT;
  shadowConfig.rasterizationInfo.cullMode = VK_CULL_MODE_BACK_BIT;
  shadowConfig.rasterizationInfo.frontFace = VK_FRONT_FACE_COUNTER_CLOCKWISE;
  shadowConfig.rasterizationInfo.depthClampEnable = VK_TRUE;
  shadowConfig.rasterizationInfo.depthBiasEnable = VK_TRUE;
  shadowConfig.rasterizationInfo.depthBiasConstantFactor = 1.f;
  shadowConfig.rasterizationInfo.depthBiasSlopeFactor = 1.75f;
  shadowSolidPipeline = std::make_unique<LvePipeline>(lveDevice, "shaders/shadow.vert.spv", "", shadowConfig);
  shadowConfig.rasterizationInfo.cullMode = VK_CULL_MODE_NONE; // crossed-quad plants & foliage are double-sided
  shadowCutoutPipeline = std::make_unique<LvePipeline>(lveDevice, "shaders/shadow.vert.spv",
                                                       "shaders/shadow_cutout.frag.spv", shadowConfig);
}

void ChunkRenderSystem::renderEntities(FrameInfo &frameInfo, const std::vector<EntityDraw> &entities) {
  if (entities.empty())
    return;
  entityPipeline->bind(frameInfo.commandBuffer);
  bindDescriptorSets(frameInfo);
  for (const EntityDraw &e : entities) {
    SimplePushConstantData push{};
    push.modelMatrix = e.model;
    push.previousModelMatrix = e.previousModel;
    push.normalMatrix[2] = e.tint;  // mob.vert: colour multiplier
    push.normalMatrix[3] = e.light; // mob.vert: voxel light
    vkCmdPushConstants(frameInfo.commandBuffer, pipelineLayout, VK_SHADER_STAGE_VERTEX_BIT | VK_SHADER_STAGE_FRAGMENT_BIT,
                       0, sizeof(SimplePushConstantData), &push);
    e.mesh->bind(frameInfo.commandBuffer);
    e.mesh->draw(frameInfo.commandBuffer);
  }
}

void ChunkRenderSystem::renderShadowCasters(FrameInfo &frameInfo, const glm::mat4 &lightViewProjection,
                                            glm::vec3 toLight, bool skipBuried, bool plants,
                                            const std::vector<EntityDraw> &entities) {
  VkCommandBuffer cmd = frameInfo.commandBuffer;
  // A chunk can cast into the cascade if its box overlaps the cascade's square (depth: anything
  // in front of the far plane; the near side is depth-clamped).
  auto overlaps = [&](const LveChunk &chunk, int minY, int maxY) {
    if (maxY < minY)
      return false;
    const glm::vec3 lo = chunk.transform.translation + glm::vec3{-0.5f, minY - 0.5f, -0.5f};
    const glm::vec3 hi = chunk.transform.translation + glm::vec3{CHUNK_SIZE_X - 0.5f, maxY + 0.5f, CHUNK_SIZE_Z - 0.5f};
    glm::vec3 minClip{1e9f}, maxClip{-1e9f};
    for (int corner = 0; corner < 8; corner++) {
      const glm::vec3 p{corner & 1 ? hi.x : lo.x, corner & 2 ? hi.y : lo.y, corner & 4 ? hi.z : lo.z};
      const glm::vec3 clip = glm::vec3(lightViewProjection * glm::vec4(p, 1.f)); // orthographic: w = 1
      minClip = glm::min(minClip, clip);
      maxClip = glm::max(maxClip, clip);
    }
    return maxClip.x >= -1.f && minClip.x <= 1.f && maxClip.y >= -1.f && minClip.y <= 1.f && minClip.z <= 1.f;
  };

  std::vector<LveChunk *> casters;
  for (auto &chunk : frameInfo.chunks)
    if (overlaps(*chunk, chunk->meshMinY, chunk->meshMaxY))
      casters.push_back(chunk.get());

  // Only faces turned towards the light cast (the others are back faces to it).
  uint32_t litDirections = 0;
  for (uint32_t d = 0; d < 6; d++)
    if (glm::dot(ChunkVertex::NORMALS[d], toLight) > 0.f)
      litDirections |= 1u << d;

  bindDescriptorSets(frameInfo);
  bindQuadIndices(cmd);
  for (auto [pipeline, layer] : {std::pair{shadowSolidPipeline.get(), RenderLayer::Solid},
                                 std::pair{shadowCutoutPipeline.get(), RenderLayer::Cutout}}) {
    pipeline->bind(cmd);
    for (LveChunk *chunk : casters) {
      auto model = chunk->getModel(layer);
      if (!model)
        continue;
      auto bindMesh = [&] {
        SimplePushConstantData push{};
        push.modelMatrix = lightViewProjection * chunk->transform.mat4();
        vkCmdPushConstants(cmd, pipelineLayout, VK_SHADER_STAGE_VERTEX_BIT | VK_SHADER_STAGE_FRAGMENT_BIT, 0,
                           sizeof(SimplePushConstantData), &push);
        model->bind(cmd);
      };
      if (model->hasSections()) {
        // Sealed underground sections can't shade anything the light reaches: the ground above does.
        drawSections(
            cmd, *model,
            [&](const ChunkMesh::Section &s) -> uint32_t {
              return (skipBuried && !s.hasSkyLight) || !overlaps(*chunk, s.minY, s.maxY) ? 0u : skipBuried ? litDirections : litDirections | litDirections << 6;
            },
            bindMesh);
      } else {
        const uint32_t count = plants ? model->getVertexCount() : model->plantStart();
        if (count == 0)
          continue;
        bindMesh();
        model->drawRange(cmd, 0, count);
      }
    }
  }
  shadowSolidPipeline->bind(cmd);
  for (const EntityDraw &e : entities) {
    SimplePushConstantData push{};
    push.modelMatrix = lightViewProjection * e.model;
    vkCmdPushConstants(cmd, pipelineLayout, VK_SHADER_STAGE_VERTEX_BIT | VK_SHADER_STAGE_FRAGMENT_BIT, 0,
                       sizeof(SimplePushConstantData), &push);
    e.mesh->bind(cmd);
    e.mesh->draw(cmd);
  }
}

void ChunkRenderSystem::bindQuadIndices(VkCommandBuffer cmd) {
  vkCmdBindIndexBuffer(cmd, quadIndexBuffer->getBuffer(), 0, VK_INDEX_TYPE_UINT32);
}

void ChunkRenderSystem::bindDescriptorSets(FrameInfo &frameInfo) {
  VkDescriptorSet sets[] = {frameInfo.globaleDescriptorSet, textureSet, materialSet};
  vkCmdBindDescriptorSets(frameInfo.commandBuffer, VK_PIPELINE_BIND_POINT_GRAPHICS, pipelineLayout, 0, 3, sets, 0,
                          nullptr);
}

void ChunkRenderSystem::drawLayer(FrameInfo &frameInfo, LveChunk &chunk, RenderLayer layer, bool plants) {
  auto model = chunk.getModel(layer);
  if (!model)
    return; // not meshed yet, or no faces in this layer
  if (!plants && model->plantStart() == 0)
    return;

  SimplePushConstantData push{};
  push.modelMatrix = chunk.transform.mat4();
  push.normalMatrix = glm::mat4{1.f}; // chunks never rotate
  push.previousModelMatrix = push.modelMatrix;
  vkCmdPushConstants(frameInfo.commandBuffer, pipelineLayout, VK_SHADER_STAGE_VERTEX_BIT | VK_SHADER_STAGE_FRAGMENT_BIT,
                     0, sizeof(SimplePushConstantData), &push);

  model->bind(frameInfo.commandBuffer);
  model->drawRange(frameInfo.commandBuffer, 0, plants ? model->getVertexCount() : model->plantStart());
}

template <typename Visible, typename Bind>
void ChunkRenderSystem::drawSections(VkCommandBuffer cmd, const ChunkMesh &mesh, Visible &&visibleDirections,
                                     Bind &&bindMesh) {
  bool bound = false;
  uint32_t runStart = 0, runCount = 0;
  auto flushRun = [&]() {
    if (runCount == 0)
      return;
    if (!bound)
      bindMesh();
    bound = true;
    mesh.drawRange(cmd, runStart, runCount);
    runCount = 0;
  };
  for (const auto &s : mesh.getSections()) {
    if (s.vertexCount == 0)
      continue;
    const uint32_t directions = visibleDirections(s);
    for (uint32_t d = 0; d < ChunkMesh::Section::GROUPS; d++) {
      const uint32_t first = s.firstVertex + s.directionStart[d];
      const uint32_t count = s.directionStart[d + 1] - s.directionStart[d];
      if (count == 0 || !(directions & (1u << d)))
        continue;
      if (runCount == 0 || runStart + runCount != first) { // else: one draw call for adjacent ranges
        flushRun();
        runStart = first;
      }
      runCount += count;
    }
  }
  flushRun();
}

void ChunkRenderSystem::drawSolidSectioned(FrameInfo &frameInfo, LveChunk &chunk, bool skipBuried) {
  auto model = chunk.getModel(RenderLayer::Solid);
  if (!model)
    return;
  if (!model->hasSections()) {
    drawLayer(frameInfo, chunk, RenderLayer::Solid);
    return;
  }
  const glm::vec3 base = chunk.transform.translation;
  const glm::vec3 camera = frameInfo.camera.getPosition();
  drawSections(
      frameInfo.commandBuffer, *model,
      [&](const ChunkMesh::Section &s) -> uint32_t {
        if (skipBuried && !s.hasSkyLight)
          return 0;
        const glm::vec3 lo = base + glm::vec3{-0.5f, static_cast<float>(s.minY) - 0.5f, -0.5f};
        const glm::vec3 hi =
            base + glm::vec3{CHUNK_SIZE_X - 0.5f, static_cast<float>(s.maxY) + 0.5f, CHUNK_SIZE_Z - 0.5f};
        if (!isBoxVisible(lo, hi))
          return 0;
        // A face can only be seen from the side its normal points to (ChunkVertex::NORMALS order).
        const uint32_t directions =
               (camera.y < hi.y ? 1u : 0u) | (camera.y > lo.y ? 2u : 0u) | (camera.x < hi.x ? 4u : 0u) |
               (camera.x > lo.x ? 8u : 0u) | (camera.z > lo.z ? 16u : 0u) | (camera.z < hi.z ? 32u : 0u);
        return skipBuried ? directions : directions | directions << 6; // + the ones in the dark
      },
      [&] {
        SimplePushConstantData push{};
        push.modelMatrix = chunk.transform.mat4();
        push.previousModelMatrix = push.modelMatrix;
        vkCmdPushConstants(frameInfo.commandBuffer, pipelineLayout,
                           VK_SHADER_STAGE_VERTEX_BIT | VK_SHADER_STAGE_FRAGMENT_BIT, 0,
                           sizeof(SimplePushConstantData), &push);
        model->bind(frameInfo.commandBuffer);
      });
}

void ChunkRenderSystem::updateFrustum(const glm::mat4 &viewProjection) {
  // Gribb-Hartmann plane extraction for Vulkan clip space (depth 0..1). Rows of the matrix:
  auto row = [&](int i) {
    return glm::vec4{viewProjection[0][i], viewProjection[1][i], viewProjection[2][i], viewProjection[3][i]};
  };
  frustum = {row(3) + row(0), row(3) - row(0), row(3) + row(1), row(3) - row(1), row(2), row(3) - row(2)};
}

bool ChunkRenderSystem::isBoxVisible(const glm::vec3 &lo, const glm::vec3 &hi) const {
  for (const glm::vec4 &plane : frustum) {
    const glm::vec3 p{plane.x >= 0.f ? hi.x : lo.x, plane.y >= 0.f ? hi.y : lo.y, plane.z >= 0.f ? hi.z : lo.z};
    if (glm::dot(glm::vec3(plane), p) + plane.w < 0.f)
      return false;
  }
  return true;
}

bool ChunkRenderSystem::isVisible(const LveChunk &chunk) const {
  if (chunk.meshMaxY < chunk.meshMinY)
    return false; // empty
  const glm::vec3 lo = chunk.transform.translation + glm::vec3{-0.5f, chunk.meshMinY - 0.5f, -0.5f};
  const glm::vec3 hi = chunk.transform.translation +
                       glm::vec3{CHUNK_SIZE_X - 0.5f, chunk.meshMaxY + 0.5f, CHUNK_SIZE_Z - 0.5f};
  return isBoxVisible(lo, hi);
}

void ChunkRenderSystem::renderChunks(FrameInfo &frameInfo, bool cameraAboveGround) {
  updateFrustum(frameInfo.camera.getProjection() * frameInfo.camera.getView());
  const glm::vec3 camera = frameInfo.camera.getPosition();

  // Single frustum-cull pass + front-to-back sort (maximizes GPU Early-Z rejection on mountains).
  // Meshing jobs are prioritized closest-first: immediate surroundings first (360 deg), then
  // frustum-visible chunks nearest to farthest, then off-screen chunks nearest to farthest.
  visibleChunks.clear();
  dirtyCandidates.clear();
  constexpr float NEAR_PRIORITY_RADIUS = 2.5f * CHUNK_SIZE_X;
  constexpr float NEAR_PRIORITY_RADIUS_SQ = NEAR_PRIORITY_RADIUS * NEAR_PRIORITY_RADIUS;

  for (size_t i = 0; i < frameInfo.chunks.size(); i++) {
    const auto &chunk = frameInfo.chunks[i];
    const float dx = chunk->transform.translation.x + CHUNK_SIZE_X * 0.5f - camera.x;
    const float dz = chunk->transform.translation.z + CHUNK_SIZE_Z * 0.5f - camera.z;
    const float distSq = dx * dx + dz * dz;
    const bool visible = isVisible(*chunk);

    // Interior level of detail: remesh chunks with indoor furniture that crossed the radius
    // (in at -16 blocks, out at +32, so standing on the boundary doesn't thrash).
    if (chunk->hasInteriors && !chunk->dirtyMesh && !chunk->hasStartedThread) {
      const float d = std::sqrt(distSq);
      if (chunk->meshedInteriors ? d > LveChunk::INTERIOR_DETAIL_RADIUS + 32.f : d < LveChunk::INTERIOR_DETAIL_RADIUS - 16.f)
        chunk->dirtyMesh = true;
    }
    if (chunk->dirtyMesh && !chunk->hasStartedThread) {
      if (chunk->urgentMesh.exchange(false)) {
        chunk->hasStartedThread = true;
        pool.enqueueFront([chunk, camera] { chunk->generateMeshes(camera); }); // block edit: jump the queue
      } else {
        const uint8_t tier = distSq <= NEAR_PRIORITY_RADIUS_SQ ? 0 : (visible ? 1 : 2);
        dirtyCandidates.push_back({tier, distSq, i});
      }
    }
    if (visible)
      visibleChunks.emplace_back(distSq, chunk.get());
  }

  if (!dirtyCandidates.empty()) {
    // Keep a bounded backlog so workers stay saturated without clogging the queue with hundreds
    // of far-away chunks; if the camera moves or turns, priorities adapt on the next frame.
    const size_t maxQueued = std::max<size_t>(pool.threadCount() * 4, 16);
    const size_t queued = pool.pendingTasks();
    if (queued < maxQueued) {
      const size_t toEnqueue = std::min(maxQueued - queued, dirtyCandidates.size());
      auto cmp = [](const DirtyCandidate &a, const DirtyCandidate &b) {
        if (a.tier != b.tier)
          return a.tier < b.tier;
        return a.distSq < b.distSq;
      };
      if (toEnqueue < dirtyCandidates.size()) {
        std::partial_sort(dirtyCandidates.begin(), dirtyCandidates.begin() + static_cast<ptrdiff_t>(toEnqueue),
                          dirtyCandidates.end(), cmp);
      } else {
        std::sort(dirtyCandidates.begin(), dirtyCandidates.end(), cmp);
      }
      for (size_t k = 0; k < toEnqueue; k++) {
        const auto &chunk = frameInfo.chunks[dirtyCandidates[k].chunkIndex];
        chunk->hasStartedThread = true;
        pool.enqueue([chunk, camera] { chunk->generateMeshes(camera); });
      }
    }
  }

  std::sort(visibleChunks.begin(), visibleChunks.end(), [](const auto &a, const auto &b) { return a.first < b.first; });
  drawnChunks = visibleChunks.size();

  constexpr float CAVE_CULL_DIST_SQ = 72.f * 72.f; // keep nearby caves intact (cave entrances)
  solidPipeline->bind(frameInfo.commandBuffer);
  bindDescriptorSets(frameInfo);
  bindQuadIndices(frameInfo.commandBuffer);
  for (const auto &[distSq, chunk] : visibleChunks)
    drawSolidSectioned(frameInfo, *chunk, cameraAboveGround && distSq > CAVE_CULL_DIST_SQ);

  constexpr float PLANT_DISTANCE = 288.f; // beyond this grass and flowers are a few pixels: not drawn
  cutoutPipeline->bind(frameInfo.commandBuffer);
  for (const auto &[distSq, chunk] : visibleChunks)
    drawLayer(frameInfo, *chunk, RenderLayer::Cutout, distSq < PLANT_DISTANCE * PLANT_DISTANCE);
}

void ChunkRenderSystem::drawDistant(FrameInfo &frameInfo, const std::vector<DistantDraw> &draws) {
  bindQuadIndices(frameInfo.commandBuffer);
  for (const DistantDraw &draw : draws) {
    if (!isBoxVisible(draw.lo, draw.hi))
      continue;
    SimplePushConstantData push{};
    push.modelMatrix[3] = glm::vec4{draw.origin, 1.f};
    push.previousModelMatrix = push.modelMatrix;
    vkCmdPushConstants(frameInfo.commandBuffer, pipelineLayout, VK_SHADER_STAGE_VERTEX_BIT | VK_SHADER_STAGE_FRAGMENT_BIT,
                       0, sizeof(SimplePushConstantData), &push);
    draw.mesh->bind(frameInfo.commandBuffer);
    for (const auto &[first, count] : draw.ranges)
      draw.mesh->drawRange(frameInfo.commandBuffer, first, count);
  }
}

void ChunkRenderSystem::renderDistant(FrameInfo &frameInfo, const std::vector<DistantDraw> &draws) {
  if (draws.empty())
    return;
  solidPipeline->bind(frameInfo.commandBuffer);
  bindDescriptorSets(frameInfo);
  drawDistant(frameInfo, draws);
}

void ChunkRenderSystem::renderTranslucent(FrameInfo &frameInfo, VkDescriptorSet rtSceneSet,
                                          const std::vector<DistantDraw> &distantWater) {
  // Chunks are drawn back to front by distance to their centre column; within a chunk the
  // quads are drawn in the order of its (asynchronously) sorted index buffer.
  const glm::vec3 camera = frameInfo.camera.getPosition();
  std::vector<std::pair<float, LveChunk *>> sorted;
  sorted.reserve(visibleChunks.size());
  for (const auto &chunk : frameInfo.chunks) {
    if (!isVisible(*chunk))
      continue;
    const TranslucentDraw draw = chunk->getTranslucent();
    if (!draw.geometry)
      continue;
    const glm::vec3 centre = chunk->transform.translation + glm::vec3(CHUNK_SIZE_X / 2.f, 0.f, CHUNK_SIZE_Z / 2.f);
    const glm::vec2 offset{centre.x - camera.x, centre.z - camera.z};
    const float distanceSquared = glm::dot(offset, offset);
    sorted.emplace_back(distanceSquared, chunk.get());

    scheduleSort(chunk, draw, camera, distanceSquared);
  }
  std::sort(sorted.begin(), sorted.end(), [](const auto &a, const auto &b) { return a.first > b.first; });

  if (rtSceneSet != VK_NULL_HANDLE && translucentRtPipeline) {
    translucentRtPipeline->bind(frameInfo.commandBuffer);
    VkDescriptorSet sets[] = {frameInfo.globaleDescriptorSet, textureSet, materialSet, rtSceneSet};
    vkCmdBindDescriptorSets(frameInfo.commandBuffer, VK_PIPELINE_BIND_POINT_GRAPHICS, rtPipelineLayout, 0, 4, sets, 0,
                            nullptr);
  } else {
    translucentPipeline->bind(frameInfo.commandBuffer);
    bindDescriptorSets(frameInfo);
  }
  drawDistant(frameInfo, distantWater);
  for (auto &[distance, chunk] : sorted) {
    drawTranslucent(frameInfo, *chunk);
  }
}

void ChunkRenderSystem::scheduleSort(const std::shared_ptr<LveChunk> &chunkPtr, const TranslucentDraw &draw,
                                     glm::vec3 camera, float distanceSquared) {
  LveChunk &chunk = *chunkPtr;
  // Only nearby chunks: far away, quads overlap too little on screen for order to matter.
  constexpr float SORT_RADIUS = 3.f * CHUNK_SIZE_X;
  constexpr float RESORT_DISTANCE = 1.f; // blocks the camera must move before re-sorting
  if (!sortingEnabled || distanceSquared > SORT_RADIUS * SORT_RADIUS || chunk.sortPending)
    return;

  const glm::vec3 moved = camera - chunk.lastSortCamera;
  const bool newGeometry = draw.geometry->generation != chunk.lastSortGeneration;
  if (!newGeometry && glm::dot(moved, moved) < RESORT_DISTANCE * RESORT_DISTANCE)
    return;

  chunk.sortPending = true;
  chunk.lastSortCamera = camera;
  chunk.lastSortGeneration = draw.geometry->generation;
  pool.enqueue([chunkPtr, camera] { chunkPtr->sortTranslucent(camera); });
}

void ChunkRenderSystem::drawTranslucent(FrameInfo &frameInfo, LveChunk &chunk) {
  // Holding `draw` keeps the buffers alive while recording; the deletion queue covers
  // the GPU side after that.
  const TranslucentDraw draw = chunk.getTranslucent();
  if (!draw.geometry)
    return;

  SimplePushConstantData push{};
  push.modelMatrix = chunk.transform.mat4();
  push.normalMatrix = glm::mat4{1.f};
  push.previousModelMatrix = push.modelMatrix;
  vkCmdPushConstants(frameInfo.commandBuffer, pipelineLayout, VK_SHADER_STAGE_VERTEX_BIT | VK_SHADER_STAGE_FRAGMENT_BIT,
                     0, sizeof(SimplePushConstantData), &push);

  draw.geometry->vertices->bind(frameInfo.commandBuffer); // vertex buffer only
  vkCmdBindIndexBuffer(frameInfo.commandBuffer, draw.indices->getBuffer(), 0, VK_INDEX_TYPE_UINT32);
  vkCmdDrawIndexed(frameInfo.commandBuffer, draw.indexCount, 1, 0, 0, 0);
}
} // namespace lve
