#include "chunk_render_system.hpp"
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
#include <iostream>
#include <stdexcept>
#include <thread>

namespace lve {

struct SimplePushConstantData {
  glm::mat4 modelMatrix{1.f};
  glm::mat4 normalMatrix{1.f};
};

ChunkRenderSystem::ChunkRenderSystem(LveDevice &device, VkRenderPass renderPass, VkDescriptorSetLayout globalSetLayout,
                                     VkDescriptorSetLayout textureSetLayout, VkDescriptorSet textureSet)
    : lveDevice{device}, textureSet{textureSet}, pool(6) {
  createPipelineLayout(globalSetLayout, textureSetLayout);
  createPipelines(renderPass);
}

ChunkRenderSystem::~ChunkRenderSystem() {
  stopMeshing();
  vkDestroyPipelineLayout(lveDevice.device(), pipelineLayout, nullptr);
}

void ChunkRenderSystem::stopMeshing() { pool.shutdown(); }

void ChunkRenderSystem::createPipelineLayout(VkDescriptorSetLayout globalSetLayout,
                                             VkDescriptorSetLayout textureSetLayout) {
  VkPushConstantRange pushConstantRange{};
  pushConstantRange.stageFlags = VK_SHADER_STAGE_VERTEX_BIT | VK_SHADER_STAGE_FRAGMENT_BIT;
  pushConstantRange.offset = 0;
  pushConstantRange.size = sizeof(SimplePushConstantData);

  // set 0: global UBO, set 1: block textures
  std::vector<VkDescriptorSetLayout> descriptorSetLayouts{globalSetLayout, textureSetLayout};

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

void ChunkRenderSystem::createPipelines(VkRenderPass renderPass) {
  assert(pipelineLayout != nullptr && "Cannot create pipeline before pipeline layout");

  PipelineConfigInfo solidConfig{};
  LvePipeline::defaultPipelineConfigInfo(solidConfig);
  solidConfig.renderPass = renderPass;
  solidConfig.pipelineLayout = pipelineLayout;
  solidPipeline =
      std::make_unique<LvePipeline>(lveDevice, "shaders/chunk.vert.spv", "shaders/chunk.frag.spv", solidConfig);

  // Translucent: blend over what's already drawn; depth-test against opaque geometry but
  // don't write depth, so translucent surfaces never hide each other or what's behind them.
  PipelineConfigInfo translucentConfig{};
  LvePipeline::defaultPipelineConfigInfo(translucentConfig);
  LvePipeline::enableAlphaBlending(translucentConfig);
  translucentConfig.depthStencilInfo.depthWriteEnable = VK_FALSE;
  translucentConfig.renderPass = renderPass;
  translucentConfig.pipelineLayout = pipelineLayout;
  translucentPipeline =
      std::make_unique<LvePipeline>(lveDevice, "shaders/chunk.vert.spv", "shaders/chunk.frag.spv", translucentConfig);
}

void ChunkRenderSystem::bindDescriptorSets(FrameInfo &frameInfo) {
  VkDescriptorSet sets[] = {frameInfo.globaleDescriptorSet, textureSet};
  vkCmdBindDescriptorSets(frameInfo.commandBuffer, VK_PIPELINE_BIND_POINT_GRAPHICS, pipelineLayout, 0, 2, sets, 0,
                          nullptr);
}

void ChunkRenderSystem::drawLayer(FrameInfo &frameInfo, LveChunk &chunk, RenderLayer layer) {
  auto model = chunk.getModel(layer);
  if (!model)
    return; // not meshed yet, or no faces in this layer

  SimplePushConstantData push{};
  push.modelMatrix = chunk.transform.mat4();
  push.normalMatrix = chunk.transform.normalMatrix();
  vkCmdPushConstants(frameInfo.commandBuffer, pipelineLayout, VK_SHADER_STAGE_VERTEX_BIT | VK_SHADER_STAGE_FRAGMENT_BIT,
                     0, sizeof(SimplePushConstantData), &push);

  model->bind(frameInfo.commandBuffer);
  model->draw(frameInfo.commandBuffer);
}

void ChunkRenderSystem::renderChunks(FrameInfo &frameInfo) {
  solidPipeline->bind(frameInfo.commandBuffer);
  bindDescriptorSets(frameInfo);

  for (auto &chunk : frameInfo.chunks) {
    // This should probably NOT be done here, but oh well...
    // TODO: Move mesh-generation to somewhere else (tm)
    if (chunk->dirtyMesh && !chunk->hasStartedThread) {
      chunk->hasStartedThread = true;
      pool.enqueue([chunk] { chunk->generateMeshes(); });
    }

    // Draws the current models (old ones while a remesh is running; none before the first).
    drawLayer(frameInfo, *chunk, RenderLayer::Solid);
  }
}

void ChunkRenderSystem::renderTranslucent(FrameInfo &frameInfo) {
  // Back to front by distance from the camera to the chunk's centre column. Faces inside a
  // chunk are not sorted yet (fine for a flat sea).
  const glm::vec3 camera = frameInfo.camera.getPosition();
  std::vector<std::pair<float, LveChunk *>> sorted;
  for (auto &chunk : frameInfo.chunks) {
    if (!chunk->getModel(RenderLayer::Translucent))
      continue;
    const glm::vec3 centre = chunk->transform.translation + glm::vec3(CHUNK_SIZE_X / 2.f, 0.f, CHUNK_SIZE_Z / 2.f);
    const glm::vec2 offset{centre.x - camera.x, centre.z - camera.z};
    sorted.emplace_back(glm::dot(offset, offset), chunk.get());
  }
  std::sort(sorted.begin(), sorted.end(), [](const auto &a, const auto &b) { return a.first > b.first; });

  translucentPipeline->bind(frameInfo.commandBuffer);
  bindDescriptorSets(frameInfo);
  for (auto &[distance, chunk] : sorted) {
    drawLayer(frameInfo, *chunk, RenderLayer::Translucent);
  }
}
} // namespace lve
