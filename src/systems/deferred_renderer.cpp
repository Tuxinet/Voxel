#include "deferred_renderer.hpp"

// libs
#include <glm/glm.hpp>

// std
#include <stdexcept>

namespace lve {

namespace {
// Orders everything before against everything after (all memory). The passes are few and
// big, so a conservative barrier costs little and keeps the synchronisation obviously right.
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

uint32_t groups(uint32_t size, uint32_t local) { return (size + local - 1) / local; }

struct BloomPush {
  glm::vec2 srcTexel;
  int firstPass;
  int pad;
};

struct RtPush {
  int mode, bounces, samples, iteration;
  float alphaMin;
  int reset, source;
  float sunCone;
  int restir;
  int pad[3];
};

struct CompositePush {
  float bloomStrength;
  float bloomLevels;
  int debugView;
  int pad;
};
} // namespace

DeferredRenderer::DeferredRenderer(LveDevice &device, VkDescriptorSetLayout globalSetLayout,
                                   VkDescriptorSetLayout materialSetLayout, VkRenderPass swapChainRenderPass,
                                   VkDescriptorSetLayout rtSceneSetLayout)
    : lveDevice{device}, rtEnabled{rtSceneSetLayout != VK_NULL_HANDLE} {
  createSamplers();
  pool = LveDescriptorPool::Builder(device)
             .setMaxSets(32)
             .addPoolSize(VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, 64)
             .addPoolSize(VK_DESCRIPTOR_TYPE_STORAGE_IMAGE, 64)
             .addPoolSize(VK_DESCRIPTOR_TYPE_STORAGE_BUFFER, 8)
             .build();
  createPasses(globalSetLayout, materialSetLayout, swapChainRenderPass);

  if (rtEnabled) {
    auto builder = LveDescriptorSetLayout::Builder(device);
    for (uint32_t b = 0; b < 4; b++)
      builder.addBinding(b, VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, VK_SHADER_STAGE_COMPUTE_BIT);
    for (uint32_t b = 4; b < 12; b++)
      builder.addBinding(b, VK_DESCRIPTOR_TYPE_STORAGE_IMAGE, VK_SHADER_STAGE_COMPUTE_BIT);
    builder.addBinding(12, VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, VK_SHADER_STAGE_COMPUTE_BIT); // motion
    builder.addBinding(13, VK_DESCRIPTOR_TYPE_STORAGE_IMAGE, VK_SHADER_STAGE_COMPUTE_BIT);          // moments prev
    builder.addBinding(14, VK_DESCRIPTOR_TYPE_STORAGE_IMAGE, VK_SHADER_STAGE_COMPUTE_BIT);          // moments cur
    for (uint32_t b = 15; b <= 20; b++) // ReSTIR reservoirs (prev, cur, temp)
      builder.addBinding(b, VK_DESCRIPTOR_TYPE_STORAGE_IMAGE, VK_SHADER_STAGE_COMPUTE_BIT);
    rtTrace.setLayout = builder.build();
    const VkDescriptorSetLayout passLayout = rtTrace.setLayout->getDescriptorSetLayout();
    for (auto [pass, shader] : {std::pair{&rtTrace, "shaders/rt_trace.comp.spv"},
                                {&rtTemporal, "shaders/rt_temporal.comp.spv"},
                                {&rtAtrous, "shaders/rt_atrous.comp.spv"},
                                {&rtResolve, "shaders/rt_resolve.comp.spv"},
                                {&rtRestirTemporal, "shaders/rt_restir_temporal.comp.spv"},
                                {&rtRestirSpatial, "shaders/rt_restir_spatial.comp.spv"}}) {
      pass->layout = makeLayout({globalSetLayout, passLayout, materialSetLayout, rtSceneSetLayout}, sizeof(RtPush));
      pass->pipeline = std::make_unique<LveComputePipeline>(lveDevice, shader, pass->layout);
    }
    for (auto &set : rtSets)
      pool->allocateDescriptor(passLayout, set);
  }

  exposureBuffer = std::make_unique<LveBuffer>(device, sizeof(float), 4,
                                               VK_BUFFER_USAGE_STORAGE_BUFFER_BIT | VK_BUFFER_USAGE_TRANSFER_DST_BIT,
                                               VK_MEMORY_PROPERTY_DEVICE_LOCAL_BIT);
}

DeferredRenderer::~DeferredRenderer() {
  VkDevice dev = lveDevice.device();
  for (Pass *pass : {&lightingPass, &exposurePass, &bloomDownPass, &bloomUpPass, &skyShPass, &rtTrace, &rtTemporal,
                     &rtAtrous, &rtResolve, &rtRestirTemporal, &rtRestirSpatial}) {
    pass->pipeline.reset();
    vkDestroyPipelineLayout(dev, pass->layout, nullptr);
  }
  compositePipeline.reset();
  vkDestroyPipelineLayout(dev, compositeLayout, nullptr);
  vkDestroySampler(dev, nearestSampler, nullptr);
  vkDestroySampler(dev, linearSampler, nullptr);
}

void DeferredRenderer::createSamplers() {
  VkSamplerCreateInfo info{VK_STRUCTURE_TYPE_SAMPLER_CREATE_INFO};
  info.magFilter = info.minFilter = VK_FILTER_NEAREST;
  info.mipmapMode = VK_SAMPLER_MIPMAP_MODE_NEAREST;
  info.addressModeU = info.addressModeV = info.addressModeW = VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_EDGE;
  info.maxLod = 0.f;
  if (vkCreateSampler(lveDevice.device(), &info, nullptr, &nearestSampler) != VK_SUCCESS)
    throw std::runtime_error("failed to create sampler");
  info.magFilter = info.minFilter = VK_FILTER_LINEAR;
  if (vkCreateSampler(lveDevice.device(), &info, nullptr, &linearSampler) != VK_SUCCESS)
    throw std::runtime_error("failed to create sampler");
}

VkPipelineLayout DeferredRenderer::makeLayout(std::vector<VkDescriptorSetLayout> sets, uint32_t pushConstantSize) {
  VkPushConstantRange range{VK_SHADER_STAGE_COMPUTE_BIT | VK_SHADER_STAGE_FRAGMENT_BIT, 0, pushConstantSize};
  VkPipelineLayoutCreateInfo info{VK_STRUCTURE_TYPE_PIPELINE_LAYOUT_CREATE_INFO};
  info.setLayoutCount = static_cast<uint32_t>(sets.size());
  info.pSetLayouts = sets.data();
  info.pushConstantRangeCount = pushConstantSize ? 1 : 0;
  info.pPushConstantRanges = &range;
  VkPipelineLayout layout;
  if (vkCreatePipelineLayout(lveDevice.device(), &info, nullptr, &layout) != VK_SUCCESS)
    throw std::runtime_error("failed to create pipeline layout");
  return layout;
}

void DeferredRenderer::createPasses(VkDescriptorSetLayout globalSetLayout, VkDescriptorSetLayout materialSetLayout,
                                    VkRenderPass swapChainRenderPass) {
  constexpr auto SAMPLED = VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER;
  constexpr auto STORAGE = VK_DESCRIPTOR_TYPE_STORAGE_IMAGE;
  constexpr auto COMPUTE = VK_SHADER_STAGE_COMPUTE_BIT;

  lightingPass.setLayout = LveDescriptorSetLayout::Builder(lveDevice)
                               .addBinding(0, SAMPLED, COMPUTE)
                               .addBinding(1, SAMPLED, COMPUTE)
                               .addBinding(2, SAMPLED, COMPUTE)
                               .addBinding(3, SAMPLED, COMPUTE)
                               .addBinding(4, STORAGE, COMPUTE)
                               .build();
  lightingPass.layout =
      makeLayout({globalSetLayout, lightingPass.setLayout->getDescriptorSetLayout(), materialSetLayout}, 0);
  lightingPass.pipeline =
      std::make_unique<LveComputePipeline>(lveDevice, "shaders/lighting.comp.spv", lightingPass.layout);

  skyShPass.layout = makeLayout({globalSetLayout}, 0);
  skyShPass.pipeline = std::make_unique<LveComputePipeline>(lveDevice, "shaders/sky_sh.comp.spv", skyShPass.layout);

  exposurePass.setLayout = LveDescriptorSetLayout::Builder(lveDevice)
                               .addBinding(0, SAMPLED, COMPUTE)
                               .addBinding(1, VK_DESCRIPTOR_TYPE_STORAGE_BUFFER, COMPUTE)
                               .build();
  exposurePass.layout = makeLayout({globalSetLayout, exposurePass.setLayout->getDescriptorSetLayout()}, 16);
  exposurePass.pipeline =
      std::make_unique<LveComputePipeline>(lveDevice, "shaders/exposure.comp.spv", exposurePass.layout);

  for (Pass *pass : {&bloomDownPass, &bloomUpPass}) {
    pass->setLayout =
        LveDescriptorSetLayout::Builder(lveDevice).addBinding(0, SAMPLED, COMPUTE).addBinding(1, STORAGE, COMPUTE).build();
    pass->layout = makeLayout({pass->setLayout->getDescriptorSetLayout()}, sizeof(BloomPush));
  }
  bloomDownPass.pipeline =
      std::make_unique<LveComputePipeline>(lveDevice, "shaders/bloom_down.comp.spv", bloomDownPass.layout);
  bloomUpPass.pipeline = std::make_unique<LveComputePipeline>(lveDevice, "shaders/bloom_up.comp.spv", bloomUpPass.layout);

  compositeSetLayout = LveDescriptorSetLayout::Builder(lveDevice)
                           .addBinding(0, SAMPLED, VK_SHADER_STAGE_FRAGMENT_BIT)
                           .addBinding(1, SAMPLED, VK_SHADER_STAGE_FRAGMENT_BIT)
                           .addBinding(2, VK_DESCRIPTOR_TYPE_STORAGE_BUFFER, VK_SHADER_STAGE_FRAGMENT_BIT)
                           .build();
  compositeLayout = makeLayout({compositeSetLayout->getDescriptorSetLayout()}, sizeof(CompositePush));
  PipelineConfigInfo config{};
  LvePipeline::defaultPipelineConfigInfo(config);
  config.bindingDescriptions.clear();
  config.attributeDescriptions.clear();
  config.depthStencilInfo.depthTestEnable = VK_FALSE;
  config.depthStencilInfo.depthWriteEnable = VK_FALSE;
  config.renderPass = swapChainRenderPass;
  config.pipelineLayout = compositeLayout;
  compositePipeline =
      std::make_unique<LvePipeline>(lveDevice, "shaders/fullscreen.vert.spv", "shaders/composite.frag.spv", config);

  // Sets are allocated once and rewritten when the targets are recreated.
  pool->allocateDescriptor(lightingPass.setLayout->getDescriptorSetLayout(), lightingSet);
  pool->allocateDescriptor(exposurePass.setLayout->getDescriptorSetLayout(), exposureSet);
  for (int i = 0; i < BLOOM_LEVELS; i++) {
    pool->allocateDescriptor(bloomDownPass.setLayout->getDescriptorSetLayout(), bloomDownSets[i]);
    pool->allocateDescriptor(bloomUpPass.setLayout->getDescriptorSetLayout(), bloomUpSets[i]);
  }
  pool->allocateDescriptor(compositeSetLayout->getDescriptorSetLayout(), compositeSet);
}

void DeferredRenderer::resize(VkExtent2D extent) {
  if (extent.width == size.width && extent.height == size.height)
    return;
  vkDeviceWaitIdle(lveDevice.device()); // the old targets may still be in use
  size = extent;
  createTargets();
  writeDescriptors();
}

void DeferredRenderer::createTargets() {
  auto colorTarget = [&](VkFormat format, VkImageUsageFlags extra) {
    LveImage::Desc desc;
    desc.extent = size;
    desc.format = format;
    desc.usage = VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT | VK_IMAGE_USAGE_SAMPLED_BIT | extra;
    return std::make_unique<LveImage>(lveDevice, desc);
  };
  albedo = colorTarget(ALBEDO_FORMAT, 0);
  light = colorTarget(LIGHT_FORMAT, 0);
  normal = colorTarget(NORMAL_FORMAT, 0);
  motion = colorTarget(MOTION_FORMAT, 0);
  hdr = colorTarget(HDR_FORMAT, VK_IMAGE_USAGE_STORAGE_BIT);

  LveImage::Desc depthDesc;
  depthDesc.extent = size;
  depthDesc.format = DEPTH_FORMAT;
  depthDesc.usage = VK_IMAGE_USAGE_DEPTH_STENCIL_ATTACHMENT_BIT | VK_IMAGE_USAGE_SAMPLED_BIT;
  depthDesc.aspect = VK_IMAGE_ASPECT_DEPTH_BIT;
  depth = std::make_unique<LveImage>(lveDevice, depthDesc);

  if (rtEnabled) {
    auto storageTarget = [&](VkFormat format) {
      LveImage::Desc desc;
      desc.extent = size;
      desc.format = format;
      desc.usage = VK_IMAGE_USAGE_STORAGE_BIT;
      return std::make_unique<LveImage>(lveDevice, desc);
    };
    rawLight = storageTarget(HDR_FORMAT);
    filterA = storageTarget(HDR_FORMAT);
    filterB = storageTarget(HDR_FORMAT);
    for (int i = 0; i < 2; i++) {
      history[i] = storageTarget(HDR_FORMAT);
      moments[i] = storageTarget(HDR_FORMAT);
      reservoirLight[i] = storageTarget(VK_FORMAT_R32G32B32A32_SFLOAT);
      reservoirData[i] = storageTarget(VK_FORMAT_R32G32B32A32_SFLOAT);
      geometry[i] = storageTarget(VK_FORMAT_R32G32B32A32_SFLOAT);
    }
    reservoirLightTemp = storageTarget(VK_FORMAT_R32G32B32A32_SFLOAT);
    reservoirDataTemp = storageTarget(VK_FORMAT_R32G32B32A32_SFLOAT);
    rtHistoryValid = false;
  }

  bloom.clear();
  VkExtent2D level = size;
  for (int i = 0; i < BLOOM_LEVELS; i++) {
    level = {std::max(level.width / 2, 1u), std::max(level.height / 2, 1u)};
    LveImage::Desc desc;
    desc.extent = level;
    desc.format = HDR_FORMAT;
    desc.usage = VK_IMAGE_USAGE_STORAGE_BIT | VK_IMAGE_USAGE_SAMPLED_BIT;
    bloom.push_back(std::make_unique<LveImage>(lveDevice, desc));
  }
}

void DeferredRenderer::writeDescriptors() {
  auto sampled = [](VkSampler sampler, const LveImage &image, VkImageLayout layout) {
    return VkDescriptorImageInfo{sampler, image.view(), layout};
  };
  auto storage = [](const LveImage &image) {
    return VkDescriptorImageInfo{VK_NULL_HANDLE, image.view(), VK_IMAGE_LAYOUT_GENERAL};
  };
  constexpr auto READ = VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL;
  {
    auto a = sampled(nearestSampler, *albedo, READ), l = sampled(nearestSampler, *light, READ),
         n = sampled(nearestSampler, *normal, READ),
         d = sampled(nearestSampler, *depth, VK_IMAGE_LAYOUT_DEPTH_READ_ONLY_OPTIMAL), out = storage(*hdr);
    LveDescriptorWriter(*lightingPass.setLayout, *pool)
        .writeImage(0, &a)
        .writeImage(1, &l)
        .writeImage(2, &n)
        .writeImage(3, &d)
        .writeImage(4, &out)
        .overwrite(lightingSet);
  }
  {
    auto h = sampled(nearestSampler, *hdr, VK_IMAGE_LAYOUT_GENERAL);
    auto buffer = exposureBuffer->descriptorInfo();
    LveDescriptorWriter(*exposurePass.setLayout, *pool).writeImage(0, &h).writeBuffer(1, &buffer).overwrite(exposureSet);
  }
  for (int i = 0; i < BLOOM_LEVELS; i++) {
    auto src = sampled(linearSampler, i == 0 ? *hdr : *bloom[i - 1], VK_IMAGE_LAYOUT_GENERAL);
    auto dst = storage(*bloom[i]);
    LveDescriptorWriter(*bloomDownPass.setLayout, *pool).writeImage(0, &src).writeImage(1, &dst).overwrite(bloomDownSets[i]);
    if (i + 1 < BLOOM_LEVELS) {
      auto smaller = sampled(linearSampler, *bloom[i + 1], VK_IMAGE_LAYOUT_GENERAL);
      LveDescriptorWriter(*bloomUpPass.setLayout, *pool)
          .writeImage(0, &smaller)
          .writeImage(1, &dst)
          .overwrite(bloomUpSets[i]);
    }
  }
  for (int parity = 0; rtEnabled && parity < 2; parity++) {
    auto a = sampled(nearestSampler, *albedo, READ), l = sampled(nearestSampler, *light, READ),
         n = sampled(nearestSampler, *normal, READ),
         d = sampled(nearestSampler, *depth, VK_IMAGE_LAYOUT_DEPTH_READ_ONLY_OPTIMAL);
    auto out = storage(*hdr), raw = storage(*rawLight), prev = storage(*history[1 - parity]),
         cur = storage(*history[parity]), gPrev = storage(*geometry[1 - parity]), gCur = storage(*geometry[parity]),
         fa = storage(*filterA), fb = storage(*filterB);
    auto mv = sampled(nearestSampler, *motion, READ);
    auto mPrev = storage(*moments[1 - parity]), mCur = storage(*moments[parity]);
    auto rlPrev = storage(*reservoirLight[1 - parity]), rdPrev = storage(*reservoirData[1 - parity]),
         rlCur = storage(*reservoirLight[parity]), rdCur = storage(*reservoirData[parity]),
         rlTemp = storage(*reservoirLightTemp), rdTemp = storage(*reservoirDataTemp);
    LveDescriptorWriter(*rtTrace.setLayout, *pool)
        .writeImage(0, &a)
        .writeImage(1, &l)
        .writeImage(2, &n)
        .writeImage(3, &d)
        .writeImage(4, &out)
        .writeImage(5, &raw)
        .writeImage(6, &prev)
        .writeImage(7, &cur)
        .writeImage(8, &gPrev)
        .writeImage(9, &gCur)
        .writeImage(10, &fa)
        .writeImage(11, &fb)
        .writeImage(12, &mv)
        .writeImage(13, &mPrev)
        .writeImage(14, &mCur)
        .writeImage(15, &rlPrev)
        .writeImage(16, &rdPrev)
        .writeImage(17, &rlCur)
        .writeImage(18, &rdCur)
        .writeImage(19, &rlTemp)
        .writeImage(20, &rdTemp)
        .overwrite(rtSets[parity]);
  }
  {
    auto h = sampled(linearSampler, *hdr, VK_IMAGE_LAYOUT_GENERAL);
    auto b = sampled(linearSampler, *bloom[0], VK_IMAGE_LAYOUT_GENERAL);
    auto buffer = exposureBuffer->descriptorInfo();
    LveDescriptorWriter(*compositeSetLayout, *pool)
        .writeImage(0, &h)
        .writeImage(1, &b)
        .writeBuffer(2, &buffer)
        .overwrite(compositeSet);
  }
}

void DeferredRenderer::setViewport(VkCommandBuffer cmd) {
  VkViewport viewport{0.f, 0.f, static_cast<float>(size.width), static_cast<float>(size.height), 0.f, 1.f};
  VkRect2D scissor{{0, 0}, size};
  vkCmdSetViewport(cmd, 0, 1, &viewport);
  vkCmdSetScissor(cmd, 0, 1, &scissor);
}

void DeferredRenderer::skyIrradiance(VkCommandBuffer cmd, VkDescriptorSet globalSet) {
  fullBarrier(cmd); // last frame's readers of the SH buffer are done (same queue)
  skyShPass.pipeline->bind(cmd);
  vkCmdBindDescriptorSets(cmd, VK_PIPELINE_BIND_POINT_COMPUTE, skyShPass.layout, 0, 1, &globalSet, 0, nullptr);
  vkCmdDispatch(cmd, 1, 1, 1);
  fullBarrier(cmd);
}

void DeferredRenderer::beginGBuffer(VkCommandBuffer cmd) {
  for (LveImage *target : {albedo.get(), light.get(), normal.get(), motion.get()})
    target->transition(cmd, VK_IMAGE_LAYOUT_UNDEFINED, VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL);
  depth->transition(cmd, VK_IMAGE_LAYOUT_UNDEFINED, VK_IMAGE_LAYOUT_DEPTH_ATTACHMENT_OPTIMAL);

  std::array<VkRenderingAttachmentInfo, 4> colors{};
  const LveImage *targets[4] = {albedo.get(), light.get(), normal.get(), motion.get()};
  for (int i = 0; i < 4; i++) {
    colors[i] = {VK_STRUCTURE_TYPE_RENDERING_ATTACHMENT_INFO};
    colors[i].imageView = targets[i]->view();
    colors[i].imageLayout = VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL;
    colors[i].loadOp = VK_ATTACHMENT_LOAD_OP_CLEAR;
    colors[i].storeOp = VK_ATTACHMENT_STORE_OP_STORE;
    colors[i].clearValue.color = {{0.f, 0.f, 0.f, 0.f}};
  }
  VkRenderingAttachmentInfo depthAttachment{VK_STRUCTURE_TYPE_RENDERING_ATTACHMENT_INFO};
  depthAttachment.imageView = depth->view();
  depthAttachment.imageLayout = VK_IMAGE_LAYOUT_DEPTH_ATTACHMENT_OPTIMAL;
  depthAttachment.loadOp = VK_ATTACHMENT_LOAD_OP_CLEAR;
  depthAttachment.storeOp = VK_ATTACHMENT_STORE_OP_STORE;
  depthAttachment.clearValue.depthStencil = {1.f, 0};

  VkRenderingInfo info{VK_STRUCTURE_TYPE_RENDERING_INFO};
  info.renderArea = {{0, 0}, size};
  info.layerCount = 1;
  info.colorAttachmentCount = static_cast<uint32_t>(colors.size());
  info.pColorAttachments = colors.data();
  info.pDepthAttachment = &depthAttachment;
  vkCmdBeginRendering(cmd, &info);
  setViewport(cmd);
}

void DeferredRenderer::endGBuffer(VkCommandBuffer cmd) {
  vkCmdEndRendering(cmd);
  for (LveImage *target : {albedo.get(), light.get(), normal.get(), motion.get()})
    target->transition(cmd, VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL);
  depth->transition(cmd, VK_IMAGE_LAYOUT_DEPTH_ATTACHMENT_OPTIMAL, VK_IMAGE_LAYOUT_DEPTH_READ_ONLY_OPTIMAL);
}

void DeferredRenderer::lighting(VkCommandBuffer cmd, VkDescriptorSet globalSet, VkDescriptorSet materialSet) {
  hdr->transition(cmd, VK_IMAGE_LAYOUT_UNDEFINED, VK_IMAGE_LAYOUT_GENERAL);
  lightingPass.pipeline->bind(cmd);
  VkDescriptorSet sets[] = {globalSet, lightingSet, materialSet};
  vkCmdBindDescriptorSets(cmd, VK_PIPELINE_BIND_POINT_COMPUTE, lightingPass.layout, 0, 3, sets, 0, nullptr);
  vkCmdDispatch(cmd, groups(size.width, 8), groups(size.height, 8), 1);
  fullBarrier(cmd);
}



void DeferredRenderer::rayTracedLighting(VkCommandBuffer cmd, VkDescriptorSet globalSet, VkDescriptorSet materialSet,
                                         VkDescriptorSet rtSceneSet, const RtSettings &rt) {
  hdr->transition(cmd, VK_IMAGE_LAYOUT_UNDEFINED, VK_IMAGE_LAYOUT_GENERAL);
  if (!rtHistoryValid) { // fresh targets: history images enter GENERAL once and are then kept
    for (LveImage *image : {rawLight.get(), filterA.get(), filterB.get(), history[0].get(), history[1].get(),
                            geometry[0].get(), geometry[1].get(), moments[0].get(), moments[1].get(),
                            reservoirLight[0].get(), reservoirLight[1].get(), reservoirData[0].get(),
                            reservoirData[1].get(), reservoirLightTemp.get(), reservoirDataTemp.get()})
      image->transition(cmd, VK_IMAGE_LAYOUT_UNDEFINED, VK_IMAGE_LAYOUT_GENERAL);
  }
  rtParity = 1 - rtParity;
  RtPush push{rt.mode, rt.bounces, rt.samples, 0, rt.alphaMin, (rt.reset || !rtHistoryValid) ? 1 : 0, 0, rt.sunCone,
              rt.restir ? 1 : 0, {0, 0, 0}};
  rtHistoryValid = true;

  VkDescriptorSet sets[] = {globalSet, rtSets[rtParity], materialSet, rtSceneSet};
  auto run = [&](Pass &pass) {
    pass.pipeline->bind(cmd);
    vkCmdBindDescriptorSets(cmd, VK_PIPELINE_BIND_POINT_COMPUTE, pass.layout, 0, 4, sets, 0, nullptr);
    vkCmdPushConstants(cmd, pass.layout, VK_SHADER_STAGE_COMPUTE_BIT | VK_SHADER_STAGE_FRAGMENT_BIT, 0, sizeof(push),
                       &push);
    vkCmdDispatch(cmd, groups(size.width, 8), groups(size.height, 8), 1);
    fullBarrier(cmd);
  };
  run(rtRestirTemporal); // block-light reservoirs: fresh + last frame's
  run(rtRestirSpatial);  // + neighbours'
  run(rtTrace);
  run(rtTemporal);
  constexpr int ATROUS_ITERATIONS = 4; // even: the result ends in filterB
  if (rt.denoise) {
    for (int i = 0; i < ATROUS_ITERATIONS; i++) {
      push.iteration = i;
      run(rtAtrous);
    }
    push.source = 1;
  }
  run(rtResolve);
}

void DeferredRenderer::beginForward(VkCommandBuffer cmd) {
  VkRenderingAttachmentInfo color{VK_STRUCTURE_TYPE_RENDERING_ATTACHMENT_INFO};
  color.imageView = hdr->view();
  color.imageLayout = VK_IMAGE_LAYOUT_GENERAL;
  color.loadOp = VK_ATTACHMENT_LOAD_OP_LOAD;
  color.storeOp = VK_ATTACHMENT_STORE_OP_STORE;
  VkRenderingAttachmentInfo depthAttachment{VK_STRUCTURE_TYPE_RENDERING_ATTACHMENT_INFO};
  depthAttachment.imageView = depth->view();
  depthAttachment.imageLayout = VK_IMAGE_LAYOUT_DEPTH_READ_ONLY_OPTIMAL;
  depthAttachment.loadOp = VK_ATTACHMENT_LOAD_OP_LOAD;
  depthAttachment.storeOp = VK_ATTACHMENT_STORE_OP_NONE;

  VkRenderingInfo info{VK_STRUCTURE_TYPE_RENDERING_INFO};
  info.renderArea = {{0, 0}, size};
  info.layerCount = 1;
  info.colorAttachmentCount = 1;
  info.pColorAttachments = &color;
  info.pDepthAttachment = &depthAttachment;
  vkCmdBeginRendering(cmd, &info);
  setViewport(cmd);
}

void DeferredRenderer::endForward(VkCommandBuffer cmd) {
  vkCmdEndRendering(cmd);
  fullBarrier(cmd);
}

void DeferredRenderer::postProcess(VkCommandBuffer cmd, VkDescriptorSet globalSet, float deltaTime) {
  if (!exposureInitialized) {
    vkCmdFillBuffer(cmd, exposureBuffer->getBuffer(), 0, VK_WHOLE_SIZE, 0); // 0 = "no history"
    fullBarrier(cmd);
    exposureInitialized = true;
  }

  // Auto exposure (reads the HDR image, writes the exposure buffer).
  exposurePass.pipeline->bind(cmd);
  VkDescriptorSet exposureSets[] = {globalSet, exposureSet};
  vkCmdBindDescriptorSets(cmd, VK_PIPELINE_BIND_POINT_COMPUTE, exposurePass.layout, 0, 2, exposureSets, 0, nullptr);
  const float pushDt[4] = {deltaTime, 0.f, 0.f, 0.f};
  vkCmdPushConstants(cmd, exposurePass.layout, VK_SHADER_STAGE_COMPUTE_BIT | VK_SHADER_STAGE_FRAGMENT_BIT, 0,
                     sizeof(pushDt), pushDt);
  vkCmdDispatch(cmd, 1, 1, 1);

  // Bloom: downsample chain, then upsample back adding each level.
  for (auto &level : bloom)
    level->transition(cmd, VK_IMAGE_LAYOUT_UNDEFINED, VK_IMAGE_LAYOUT_GENERAL);
  bloomDownPass.pipeline->bind(cmd);
  for (int i = 0; i < BLOOM_LEVELS; i++) {
    const VkExtent2D src = i == 0 ? size : bloom[i - 1]->extent();
    const VkExtent2D dst = bloom[i]->extent();
    BloomPush push{{1.f / src.width, 1.f / src.height}, i == 0 ? 1 : 0, 0};
    vkCmdBindDescriptorSets(cmd, VK_PIPELINE_BIND_POINT_COMPUTE, bloomDownPass.layout, 0, 1, &bloomDownSets[i], 0,
                            nullptr);
    vkCmdPushConstants(cmd, bloomDownPass.layout, VK_SHADER_STAGE_COMPUTE_BIT | VK_SHADER_STAGE_FRAGMENT_BIT, 0,
                       sizeof(push), &push);
    vkCmdDispatch(cmd, groups(dst.width, 8), groups(dst.height, 8), 1);
    fullBarrier(cmd);
  }
  bloomUpPass.pipeline->bind(cmd);
  for (int i = BLOOM_LEVELS - 2; i >= 0; i--) {
    const VkExtent2D src = bloom[i + 1]->extent();
    const VkExtent2D dst = bloom[i]->extent();
    BloomPush push{{1.f / src.width, 1.f / src.height}, 0, 0};
    vkCmdBindDescriptorSets(cmd, VK_PIPELINE_BIND_POINT_COMPUTE, bloomUpPass.layout, 0, 1, &bloomUpSets[i], 0, nullptr);
    vkCmdPushConstants(cmd, bloomUpPass.layout, VK_SHADER_STAGE_COMPUTE_BIT | VK_SHADER_STAGE_FRAGMENT_BIT, 0,
                       sizeof(push), &push);
    vkCmdDispatch(cmd, groups(dst.width, 8), groups(dst.height, 8), 1);
    fullBarrier(cmd);
  }
}

void DeferredRenderer::composite(VkCommandBuffer cmd, float bloomStrength, int debugView) {
  compositePipeline->bind(cmd);
  vkCmdBindDescriptorSets(cmd, VK_PIPELINE_BIND_POINT_GRAPHICS, compositeLayout, 0, 1, &compositeSet, 0, nullptr);
  CompositePush push{bloomStrength, static_cast<float>(BLOOM_LEVELS), debugView, 0};
  vkCmdPushConstants(cmd, compositeLayout, VK_SHADER_STAGE_COMPUTE_BIT | VK_SHADER_STAGE_FRAGMENT_BIT, 0, sizeof(push),
                     &push);
  vkCmdDraw(cmd, 3, 1, 0, 0);
}

} // namespace lve
