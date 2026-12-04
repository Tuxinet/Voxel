#include "chunk_render_system.hpp"
#include <cstddef>
#include <vulkan/vulkan_core.h>

// libs
#define GLM_FORCE_RADIANS
#define GLM_FORCE_DEPTH_ZERO_TO_ONE
#include <glm/glm.hpp>
#include <glm/gtc/constants.hpp>

// std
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
  createPipeline(renderPass);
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

void ChunkRenderSystem::createPipeline(VkRenderPass renderPass) {
  assert(pipelineLayout != nullptr && "Cannot create pipeline before pipeline layout");

  PipelineConfigInfo pipelineConfig{};
  LvePipeline::defaultPipelineConfigInfo(pipelineConfig);
  pipelineConfig.renderPass = renderPass;
  pipelineConfig.pipelineLayout = pipelineLayout;

  lvePipeline =
      std::make_unique<LvePipeline>(lveDevice, "shaders/chunk.vert.spv", "shaders/chunk.frag.spv", pipelineConfig);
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
  lvePipeline->bind(frameInfo.commandBuffer);
  bindDescriptorSets(frameInfo);

  for (auto &chunk : frameInfo.chunks) {
    // This should probably NOT be done here, but oh well...
    // TODO: Move mesh-generation to somewhere else (tm)
    if (chunk->hasStartedThread)
      continue;

    if (chunk->dirtyMesh) {
      chunk->hasStartedThread = true;
      pool.enqueue([chunk] { chunk->generateMeshes(); });
      continue;
    }

    drawLayer(frameInfo, *chunk, RenderLayer::Solid);
    // TEMP: translucent blocks drawn opaque until the blended pipeline exists.
    drawLayer(frameInfo, *chunk, RenderLayer::Translucent);
  }
}
} // namespace lve
