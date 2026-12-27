#include "deferred_renderer.hpp"

// libs
#include <glm/glm.hpp>

// std
#include <algorithm>
#include <cmath>
#include <cstring>
#include <iostream>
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
  int upscale;
};
} // namespace

DeferredRenderer::DeferredRenderer(LveDevice &device, VkDescriptorSetLayout globalSetLayout,
                                   VkDescriptorSetLayout materialSetLayout, VkRenderPass swapChainRenderPass,
                                   VkDescriptorSetLayout rtSceneSetLayout)
    : lveDevice{device}, rtEnabled{rtSceneSetLayout != VK_NULL_HANDLE} {
  createSamplers();
  pool = LveDescriptorPool::Builder(device)
             .setMaxSets(32)
             .addPoolSize(VK_DESCRIPTOR_TYPE_COMBINED_IMAGE_SAMPLER, 72)
             .addPoolSize(VK_DESCRIPTOR_TYPE_STORAGE_IMAGE, 96)
             .addPoolSize(VK_DESCRIPTOR_TYPE_STORAGE_BUFFER, 8)
             .build();
  createPasses(globalSetLayout, materialSetLayout, swapChainRenderPass);
  dlss = std::make_unique<DlssRR>(device);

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
    for (uint32_t b = 21; b <= 23; b++) // DLSS-RR prep outputs (color, normal+roughness, motion)
      builder.addBinding(b, VK_DESCRIPTOR_TYPE_STORAGE_IMAGE, VK_SHADER_STAGE_COMPUTE_BIT);
    rtTrace.setLayout = builder.build();
    const VkDescriptorSetLayout passLayout = rtTrace.setLayout->getDescriptorSetLayout();
    for (auto [pass, shader] : {std::pair{&rtTrace, "shaders/rt_trace.comp.spv"},
                                {&rtTemporal, "shaders/rt_temporal.comp.spv"},
                                {&rtAtrous, "shaders/rt_atrous.comp.spv"},
                                {&rtResolve, "shaders/rt_resolve.comp.spv"},
                                {&rtRestirTemporal, "shaders/rt_restir_temporal.comp.spv"},
                                {&rtRestirSpatial, "shaders/rt_restir_spatial.comp.spv"},
                                {&rrPrep, "shaders/rr_prep.comp.spv"}}) {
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
  dlss.reset();
  VkDevice dev = lveDevice.device();
  for (Pass *pass : {&lightingPass, &atmospherePass, &exposurePass, &bloomDownPass, &bloomUpPass, &skyShPass, &dlssMotionPass, &weatherPass, &rtTrace,
                     &rtTemporal, &rtAtrous, &rtResolve, &rtRestirTemporal, &rtRestirSpatial, &rrPrep}) {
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
                               .addBinding(5, SAMPLED, COMPUTE)
                               .addBinding(6, SAMPLED, COMPUTE)
                               .addBinding(7, SAMPLED, COMPUTE)
                               .build();
  lightingPass.layout =
      makeLayout({globalSetLayout, lightingPass.setLayout->getDescriptorSetLayout(), materialSetLayout}, 0);
  lightingPass.pipeline =
      std::make_unique<LveComputePipeline>(lveDevice, "shaders/lighting.comp.spv", lightingPass.layout);

  atmospherePass.setLayout = LveDescriptorSetLayout::Builder(lveDevice)
                                 .addBinding(0, SAMPLED, COMPUTE)
                                 .addBinding(1, STORAGE, COMPUTE)
                                 .addBinding(2, STORAGE, COMPUTE)
                                 .addBinding(3, STORAGE, COMPUTE)
                                 .addBinding(4, STORAGE, COMPUTE)
                                 .build();
  atmospherePass.layout = makeLayout({globalSetLayout, atmospherePass.setLayout->getDescriptorSetLayout()}, 0);
  atmospherePass.pipeline =
      std::make_unique<LveComputePipeline>(lveDevice, "shaders/atmosphere.comp.spv", atmospherePass.layout);

  skyShPass.layout = makeLayout({globalSetLayout}, 0);
  skyShPass.pipeline = std::make_unique<LveComputePipeline>(lveDevice, "shaders/sky_sh.comp.spv", skyShPass.layout);

  dlssMotionPass.setLayout = LveDescriptorSetLayout::Builder(lveDevice)
                                 .addBinding(0, SAMPLED, COMPUTE)
                                 .addBinding(1, SAMPLED, COMPUTE)
                                 .addBinding(2, STORAGE, COMPUTE)
                                 .build();
  dlssMotionPass.layout = makeLayout({globalSetLayout, dlssMotionPass.setLayout->getDescriptorSetLayout()}, 0);
  dlssMotionPass.pipeline =
      std::make_unique<LveComputePipeline>(lveDevice, "shaders/dlss_motion.comp.spv", dlssMotionPass.layout);

  weatherPass.setLayout = LveDescriptorSetLayout::Builder(lveDevice)
                              .addBinding(0, STORAGE, COMPUTE)
                              .addBinding(1, SAMPLED, COMPUTE)
                              .addBinding(2, VK_DESCRIPTOR_TYPE_STORAGE_BUFFER, COMPUTE)
                              .build();
  weatherPass.layout = makeLayout({globalSetLayout, weatherPass.setLayout->getDescriptorSetLayout()}, 0);
  weatherPass.pipeline = std::make_unique<LveComputePipeline>(lveDevice, "shaders/weather.comp.spv", weatherPass.layout);
  for (size_t f = 0; f < weatherBuffers.size(); f++) {
    weatherBuffers[f] = std::make_unique<LveBuffer>(lveDevice, WEATHER_DATA_BYTES, 1, VK_BUFFER_USAGE_STORAGE_BUFFER_BIT,
                                                    VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT |
                                                        VK_MEMORY_PROPERTY_HOST_COHERENT_BIT);
    weatherBuffers[f]->map();
    for (auto &set : weatherSets[f])
      pool->allocateDescriptor(weatherPass.setLayout->getDescriptorSetLayout(), set);
  }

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
  pool->allocateDescriptor(atmospherePass.setLayout->getDescriptorSetLayout(), atmosphereSet);
  pool->allocateDescriptor(exposurePass.setLayout->getDescriptorSetLayout(), exposureSet);
  pool->allocateDescriptor(dlssMotionPass.setLayout->getDescriptorSetLayout(), dlssMotionSet);
  for (int i = 0; i < BLOOM_LEVELS; i++) {
    pool->allocateDescriptor(bloomDownPass.setLayout->getDescriptorSetLayout(), bloomDownSets[i]);
    pool->allocateDescriptor(bloomUpPass.setLayout->getDescriptorSetLayout(), bloomUpSets[i]);
  }
  pool->allocateDescriptor(compositeSetLayout->getDescriptorSetLayout(), compositeSet);
}

bool DeferredRenderer::configure(VkExtent2D displayExtent, DlssQuality quality, bool wantRR, float renderScale) {
  const bool useRR = wantRR && rtEnabled && dlss && dlss->isRRAvailable();
  const DlssQuality effQuality = useRR ? (quality == DlssQuality::Off ? DlssQuality::DLAA : quality)
                                       : ((dlss && dlss->isSRAvailable()) ? quality : DlssQuality::Off);
  const bool wantDlss = (useRR || effQuality != DlssQuality::Off) && displayExtent.width >= 64 &&
                        displayExtent.height >= 32;
  const float scale = std::clamp(renderScale, 0.25f, 1.f);
  const VkExtent2D scaledExtent{std::max(1u, static_cast<uint32_t>(std::lround(displayExtent.width * scale))),
                                std::max(1u, static_cast<uint32_t>(std::lround(displayExtent.height * scale)))};
  VkExtent2D newRender = wantDlss ? dlss->queryRenderExtent(displayExtent, effQuality, useRR) : scaledExtent;

  const bool sizesChanged = displayExtent.width != displaySize.width || displayExtent.height != displaySize.height ||
                            newRender.width != renderSize.width || newRender.height != renderSize.height;
  const bool modeChanged =
      wantDlss != dlssTargetsBound || useRR != configuredRR || effQuality != configuredQuality;
  if (!sizesChanged && !modeChanged)
    return false;

  vkDeviceWaitIdle(lveDevice.device()); // the old targets / DLSS handle may still be in use
  displaySize = displayExtent;
  renderSize = newRender;
  dlssTargetsBound = wantDlss;
  configuredRR = useRR;
  configuredQuality = effQuality;

  if (dlss)
    dlss->configure(displaySize, renderSize, effQuality, useRR);
  if (wantDlss && (!dlss || !dlss->isReady())) {
    // Graceful fallback if NGX feature creation failed for this resolution/mode.
    dlssTargetsBound = false;
    configuredRR = false;
    configuredQuality = DlssQuality::Off;
    renderSize = scaledExtent;
  }
  // DLSS upscales into a display-sized HDR image; otherwise composite() upscales at the very end.
  hdrSize = dlssTargetsBound ? displaySize : renderSize;

  createTargets();
  writeDescriptors();
  return true;
}

uint32_t DeferredRenderer::atmosphereDivisor(VkExtent2D display) {
  constexpr float MAX_TEXELS = 240e3f;
  const float pixels = static_cast<float>(display.width) * static_cast<float>(display.height);
  return std::clamp(static_cast<uint32_t>(std::lround(std::sqrt(pixels / MAX_TEXELS))), 4u, 8u);
}

std::vector<VkPipelineColorBlendAttachmentState> DeferredRenderer::gBufferBlend(const LveDevice &device) {
  VkPipelineColorBlendAttachmentState write{};
  write.colorWriteMask = VK_COLOR_COMPONENT_R_BIT | VK_COLOR_COMPONENT_G_BIT | VK_COLOR_COMPONENT_B_BIT |
                         VK_COLOR_COMPONENT_A_BIT;
  std::vector<VkPipelineColorBlendAttachmentState> blend(4, write);
  if (!writesMotion(device))
    blend[3].colorWriteMask = 0;
  return blend;
}

void DeferredRenderer::createTargets() {
  auto colorTarget = [&](VkExtent2D extent, VkFormat format, VkImageUsageFlags extra) {
    LveImage::Desc desc;
    desc.extent = extent;
    desc.format = format;
    desc.usage = VK_IMAGE_USAGE_COLOR_ATTACHMENT_BIT | VK_IMAGE_USAGE_SAMPLED_BIT | extra;
    return std::make_unique<LveImage>(lveDevice, desc);
  };
  albedo = colorTarget(renderSize, ALBEDO_FORMAT, 0);
  light = colorTarget(renderSize, LIGHT_FORMAT, 0);
  normal = colorTarget(renderSize, NORMAL_FORMAT, 0);
  motion = colorTarget(renderSize, MOTION_FORMAT, 0);
  dlssColor = colorTarget(renderSize, HDR_FORMAT, VK_IMAGE_USAGE_STORAGE_BIT | VK_IMAGE_USAGE_TRANSFER_SRC_BIT);
  hdr = colorTarget(hdrSize, HDR_FORMAT, VK_IMAGE_USAGE_STORAGE_BIT | VK_IMAGE_USAGE_TRANSFER_DST_BIT);

  {
    LveImage::Desc desc;
    desc.extent = renderSize;
    desc.format = VK_FORMAT_R16G16_SFLOAT;
    desc.usage = VK_IMAGE_USAGE_STORAGE_BIT | VK_IMAGE_USAGE_SAMPLED_BIT;
    rrMotion = std::make_unique<LveImage>(lveDevice, desc);
  }

  LveImage::Desc depthDesc;
  depthDesc.extent = renderSize;
  depthDesc.format = DEPTH_FORMAT;
  depthDesc.usage = VK_IMAGE_USAGE_DEPTH_STENCIL_ATTACHMENT_BIT | VK_IMAGE_USAGE_SAMPLED_BIT;
  depthDesc.aspect = VK_IMAGE_ASPECT_DEPTH_BIT;
  depth = std::make_unique<LveImage>(lveDevice, depthDesc);

  if (rtEnabled) {
    auto storageTarget = [&](VkFormat format) {
      LveImage::Desc desc;
      desc.extent = renderSize;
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
    {
      LveImage::Desc desc;
      desc.extent = renderSize;
      desc.format = VK_FORMAT_R16G16B16A16_SFLOAT;
      desc.usage = VK_IMAGE_USAGE_STORAGE_BIT | VK_IMAGE_USAGE_SAMPLED_BIT;
      rrNormalRoughness = std::make_unique<LveImage>(lveDevice, desc);
      desc.format = VK_FORMAT_R8G8B8A8_UNORM;
      desc.usage = VK_IMAGE_USAGE_SAMPLED_BIT | VK_IMAGE_USAGE_TRANSFER_DST_BIT;
      rrSpecular = std::make_unique<LveImage>(lveDevice, desc);
    }
    rrSpecularCleared = false;
    rtHistoryValid = false;
  }

  {
    LveImage::Desc desc;
    const uint32_t divisor = atmosphereDivisor(displaySize);
    desc.extent = {(displaySize.width + divisor - 1) / divisor, (displaySize.height + divisor - 1) / divisor};
    desc.usage = VK_IMAGE_USAGE_STORAGE_BIT | VK_IMAGE_USAGE_SAMPLED_BIT;
    desc.format = HDR_FORMAT;
    cloudLow = std::make_unique<LveImage>(lveDevice, desc);
    mistLow = std::make_unique<LveImage>(lveDevice, desc);
    cloudReflection = std::make_unique<LveImage>(lveDevice, desc);
    desc.format = VK_FORMAT_R32_SFLOAT;
    mistDistanceLow = std::make_unique<LveImage>(lveDevice, desc);
  }

  bloom.clear();
  VkExtent2D level = hdrSize;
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
  const LveImage &renderHdr = dlssTargetsBound ? *dlssColor : *hdr;
  {
    auto a = sampled(nearestSampler, *albedo, READ), l = sampled(nearestSampler, *light, READ),
         n = sampled(nearestSampler, *normal, READ),
         d = sampled(nearestSampler, *depth, VK_IMAGE_LAYOUT_DEPTH_READ_ONLY_OPTIMAL), out = storage(renderHdr),
         clouds = sampled(linearSampler, *cloudLow, VK_IMAGE_LAYOUT_GENERAL),
         mist = sampled(nearestSampler, *mistLow, VK_IMAGE_LAYOUT_GENERAL),
         mistDistance = sampled(nearestSampler, *mistDistanceLow, VK_IMAGE_LAYOUT_GENERAL);
    LveDescriptorWriter(*lightingPass.setLayout, *pool)
        .writeImage(0, &a)
        .writeImage(1, &l)
        .writeImage(2, &n)
        .writeImage(3, &d)
        .writeImage(4, &out)
        .writeImage(5, &clouds)
        .writeImage(6, &mist)
        .writeImage(7, &mistDistance)
        .overwrite(lightingSet);
  }
  {
    auto d = sampled(nearestSampler, *depth, VK_IMAGE_LAYOUT_DEPTH_READ_ONLY_OPTIMAL);
    auto clouds = storage(*cloudLow), mist = storage(*mistLow), mistDistance = storage(*mistDistanceLow),
         reflection = storage(*cloudReflection);
    LveDescriptorWriter(*atmospherePass.setLayout, *pool)
        .writeImage(0, &d)
        .writeImage(1, &clouds)
        .writeImage(2, &mist)
        .writeImage(3, &mistDistance)
        .writeImage(4, &reflection)
        .overwrite(atmosphereSet);
  }
  {
    auto d = sampled(nearestSampler, *depth, VK_IMAGE_LAYOUT_DEPTH_READ_ONLY_OPTIMAL),
         mv = sampled(nearestSampler, *motion, READ), out = storage(*rrMotion);
    LveDescriptorWriter(*dlssMotionPass.setLayout, *pool)
        .writeImage(0, &d)
        .writeImage(1, &mv)
        .writeImage(2, &out)
        .overwrite(dlssMotionSet);
  }
  for (size_t f = 0; f < weatherBuffers.size(); f++) {
    for (int afterDlss = 0; afterDlss < 2; afterDlss++) {
      auto out = storage(*hdr);
      auto d = sampled(nearestSampler, *depth,
                       afterDlss ? VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL : VK_IMAGE_LAYOUT_DEPTH_READ_ONLY_OPTIMAL);
      auto buffer = weatherBuffers[f]->descriptorInfo();
      LveDescriptorWriter(*weatherPass.setLayout, *pool)
          .writeImage(0, &out)
          .writeImage(1, &d)
          .writeBuffer(2, &buffer)
          .overwrite(weatherSets[f][afterDlss]);
    }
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
    auto out = storage(renderHdr), raw = storage(*rawLight), prev = storage(*history[1 - parity]),
         cur = storage(*history[parity]), gPrev = storage(*geometry[1 - parity]), gCur = storage(*geometry[parity]),
         fa = storage(*filterA), fb = storage(*filterB);
    auto mv = sampled(nearestSampler, *motion, READ);
    auto mPrev = storage(*moments[1 - parity]), mCur = storage(*moments[parity]);
    auto rlPrev = storage(*reservoirLight[1 - parity]), rdPrev = storage(*reservoirData[1 - parity]),
         rlCur = storage(*reservoirLight[parity]), rdCur = storage(*reservoirData[parity]),
         rlTemp = storage(*reservoirLightTemp), rdTemp = storage(*reservoirDataTemp);
    auto rrCol = storage(*dlssColor), rrNorm = storage(*rrNormalRoughness), rrMv = storage(*rrMotion);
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
        .writeImage(21, &rrCol)
        .writeImage(22, &rrNorm)
        .writeImage(23, &rrMv)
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

void DeferredRenderer::setViewport(VkCommandBuffer cmd, VkExtent2D extent) {
  VkViewport viewport{0.f, 0.f, static_cast<float>(extent.width), static_cast<float>(extent.height), 0.f, 1.f};
  VkRect2D scissor{{0, 0}, extent};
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
    // Clear sky albedo to NVIDIA's recommended (0.5, 0.5, 0.5) for DLSS Ray Reconstruction;
    // raster/RT resolve shaders never read albedo on sky pixels (depth 0).
    colors[i].clearValue.color = i == 0 ? VkClearColorValue{{0.5f, 0.5f, 0.5f, 0.f}}
                                        : VkClearColorValue{{0.f, 0.f, 0.f, 0.f}};
  }
  if (!writesMotion(lveDevice)) {
    colors[3].loadOp = VK_ATTACHMENT_LOAD_OP_DONT_CARE;
    colors[3].storeOp = VK_ATTACHMENT_STORE_OP_DONT_CARE;
  }
  VkRenderingAttachmentInfo depthAttachment{VK_STRUCTURE_TYPE_RENDERING_ATTACHMENT_INFO};
  depthAttachment.imageView = depth->view();
  depthAttachment.imageLayout = VK_IMAGE_LAYOUT_DEPTH_ATTACHMENT_OPTIMAL;
  depthAttachment.loadOp = VK_ATTACHMENT_LOAD_OP_CLEAR;
  depthAttachment.storeOp = VK_ATTACHMENT_STORE_OP_STORE;
  depthAttachment.clearValue.depthStencil = {0.f, 0}; // reversed depth: 0 = far

  VkRenderingInfo info{VK_STRUCTURE_TYPE_RENDERING_INFO};
  info.renderArea = {{0, 0}, renderSize};
  info.layerCount = 1;
  info.colorAttachmentCount = static_cast<uint32_t>(colors.size());
  info.pColorAttachments = colors.data();
  info.pDepthAttachment = &depthAttachment;
  vkCmdBeginRendering(cmd, &info);
  setViewport(cmd, renderSize);
}

void DeferredRenderer::endGBuffer(VkCommandBuffer cmd) {
  vkCmdEndRendering(cmd);
  for (LveImage *target : {albedo.get(), light.get(), normal.get(), motion.get()})
    target->transition(cmd, VK_IMAGE_LAYOUT_COLOR_ATTACHMENT_OPTIMAL, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL);
  depth->transition(cmd, VK_IMAGE_LAYOUT_DEPTH_ATTACHMENT_OPTIMAL, VK_IMAGE_LAYOUT_DEPTH_READ_ONLY_OPTIMAL);
}

void DeferredRenderer::atmosphere(VkCommandBuffer cmd, VkDescriptorSet globalSet) {
  for (LveImage *image : {cloudLow.get(), mistLow.get(), mistDistanceLow.get(), cloudReflection.get()})
    image->transition(cmd, VK_IMAGE_LAYOUT_UNDEFINED, VK_IMAGE_LAYOUT_GENERAL);
  atmospherePass.pipeline->bind(cmd);
  VkDescriptorSet sets[] = {globalSet, atmosphereSet};
  vkCmdBindDescriptorSets(cmd, VK_PIPELINE_BIND_POINT_COMPUTE, atmospherePass.layout, 0, 2, sets, 0, nullptr);
  vkCmdDispatch(cmd, groups(cloudLow->extent().width, 8), groups(cloudLow->extent().height, 8), 1);
  fullBarrier(cmd);
}

void DeferredRenderer::lighting(VkCommandBuffer cmd, VkDescriptorSet globalSet, VkDescriptorSet materialSet) {
  (dlssTargetsBound ? dlssColor : hdr)->transition(cmd, VK_IMAGE_LAYOUT_UNDEFINED, VK_IMAGE_LAYOUT_GENERAL);
  lightingPass.pipeline->bind(cmd);
  VkDescriptorSet sets[] = {globalSet, lightingSet, materialSet};
  vkCmdBindDescriptorSets(cmd, VK_PIPELINE_BIND_POINT_COMPUTE, lightingPass.layout, 0, 3, sets, 0, nullptr);
  vkCmdDispatch(cmd, groups(renderSize.width, 8), groups(renderSize.height, 8), 1);
  fullBarrier(cmd);
}

void DeferredRenderer::rayTracedLighting(VkCommandBuffer cmd, VkDescriptorSet globalSet, VkDescriptorSet materialSet,
                                         VkDescriptorSet rtSceneSet, const RtSettings &rt, GpuProfiler *profiler) {
  (dlssTargetsBound ? dlssColor : hdr)->transition(cmd, VK_IMAGE_LAYOUT_UNDEFINED, VK_IMAGE_LAYOUT_GENERAL);
  if (!rtHistoryValid) { // fresh targets: history images enter GENERAL once and are then kept
    for (LveImage *image : {rawLight.get(), filterA.get(), filterB.get(), history[0].get(), history[1].get(),
                            geometry[0].get(), geometry[1].get(), moments[0].get(), moments[1].get(),
                            reservoirLight[0].get(), reservoirLight[1].get(), reservoirData[0].get(),
                            reservoirData[1].get(), reservoirLightTemp.get(), reservoirDataTemp.get(),
                            dlssColor.get(), rrNormalRoughness.get(), rrMotion.get()})
      image->transition(cmd, VK_IMAGE_LAYOUT_UNDEFINED, VK_IMAGE_LAYOUT_GENERAL);
  } else if (dlssTargetsBound) {
    // Previous DLSS frame left these in SHADER_READ_ONLY_OPTIMAL.
    for (LveImage *image : {rrNormalRoughness.get(), rrMotion.get()})
      image->transition(cmd, VK_IMAGE_LAYOUT_UNDEFINED, VK_IMAGE_LAYOUT_GENERAL);
  }
  rtParity = 1 - rtParity;
  RtPush push{rt.mode, rt.bounces, rt.samples, 0, rt.alphaMin, (rt.reset || !rtHistoryValid) ? 1 : 0, 0, rt.sunCone,
              rt.restir ? 1 : 0, {0, 0, 0}};
  rtHistoryValid = true;

  VkDescriptorSet sets[] = {globalSet, rtSets[rtParity], materialSet, rtSceneSet};
  auto run = [&](Pass &pass, const RtPush &constants) {
    pass.pipeline->bind(cmd);
    vkCmdBindDescriptorSets(cmd, VK_PIPELINE_BIND_POINT_COMPUTE, pass.layout, 0, 4, sets, 0, nullptr);
    vkCmdPushConstants(cmd, pass.layout, VK_SHADER_STAGE_COMPUTE_BIT | VK_SHADER_STAGE_FRAGMENT_BIT, 0,
                       sizeof(constants), &constants);
    vkCmdDispatch(cmd, groups(renderSize.width, 8), groups(renderSize.height, 8), 1);
    fullBarrier(cmd);
  };
  // DLSS-RR accumulates over time itself. ReSTIR's temporal reuse makes the block-light noise
  // correlated across frames (a reservoir keeps its light for many frames and the spatial pass
  // spreads it over neighbours), so lit patches blink in and out, worst at low render resolutions,
  // and RR keeps that instead of averaging it away. With RR, reuse only within the frame.
  RtPush restirPush = push;
  if (dlssRRActive())
    restirPush.reset = 1;
  int zRestir = profiler ? profiler->beginZone(cmd, "ReSTIR") : -1;
  run(rtRestirTemporal, restirPush); // block-light reservoirs: fresh + last frame's
  run(rtRestirSpatial, restirPush);  // + neighbours'
  if (profiler)
    profiler->endZone(cmd, zRestir);

  int zTrace = profiler ? profiler->beginZone(cmd, "RT trace") : -1;
  run(rtTrace, push);
  if (profiler)
    profiler->endZone(cmd, zTrace);

  if (rt.dlssRR) {
    // Compose noisy HDR colour + normals/roughness + sky motion; translucent draws on top next,
    // then runDLSS() runs DLSS Ray Reconstruction into display-res `hdr`.
    int zPrep = profiler ? profiler->beginZone(cmd, "RR prep") : -1;
    run(rrPrep, push);
    if (profiler)
      profiler->endZone(cmd, zPrep);
    return;
  }
  int zDenoise = profiler ? profiler->beginZone(cmd, "RT denoise+resolve") : -1;
  run(rtTemporal, push);
  constexpr int ATROUS_ITERATIONS = 4; // even: the result ends in filterB
  if (rt.denoise) {
    for (int i = 0; i < ATROUS_ITERATIONS; i++) {
      push.iteration = i;
      run(rtAtrous, push);
    }
    push.source = 1;
  }
  run(rtResolve, push);
  if (profiler)
    profiler->endZone(cmd, zDenoise);
}

void DeferredRenderer::beginForward(VkCommandBuffer cmd) {
  VkRenderingAttachmentInfo color{VK_STRUCTURE_TYPE_RENDERING_ATTACHMENT_INFO};
  color.imageView = (dlssTargetsBound ? dlssColor : hdr)->view();
  color.imageLayout = VK_IMAGE_LAYOUT_GENERAL;
  color.loadOp = VK_ATTACHMENT_LOAD_OP_LOAD;
  color.storeOp = VK_ATTACHMENT_STORE_OP_STORE;
  VkRenderingAttachmentInfo depthAttachment{VK_STRUCTURE_TYPE_RENDERING_ATTACHMENT_INFO};
  depthAttachment.imageView = depth->view();
  depthAttachment.imageLayout = VK_IMAGE_LAYOUT_DEPTH_READ_ONLY_OPTIMAL;
  depthAttachment.loadOp = VK_ATTACHMENT_LOAD_OP_LOAD;
  depthAttachment.storeOp = VK_ATTACHMENT_STORE_OP_NONE;

  VkRenderingInfo info{VK_STRUCTURE_TYPE_RENDERING_INFO};
  info.renderArea = {{0, 0}, renderSize};
  info.layerCount = 1;
  info.colorAttachmentCount = 1;
  info.pColorAttachments = &color;
  info.pDepthAttachment = &depthAttachment;
  vkCmdBeginRendering(cmd, &info);
  setViewport(cmd, renderSize);
}

void DeferredRenderer::endForward(VkCommandBuffer cmd) {
  vkCmdEndRendering(cmd);
  fullBarrier(cmd);
}

void DeferredRenderer::runDLSS(VkCommandBuffer cmd, VkDescriptorSet globalSet, glm::vec2 jitterOffset,
                               float frameTimeMs, bool reset) {
  const bool useRR = dlssRRActive();
  if (useRR) {
    if (!rrSpecularCleared) {
      rrSpecular->transition(cmd, VK_IMAGE_LAYOUT_UNDEFINED, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL);
      const VkClearColorValue zero{{0.f, 0.f, 0.f, 0.f}};
      const VkImageSubresourceRange range{VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, 0, 1};
      vkCmdClearColorImage(cmd, rrSpecular->image(), VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, &zero, 1, &range);
      rrSpecular->transition(cmd, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL);
      rrSpecularCleared = true;
    }
    rrNormalRoughness->transition(cmd, VK_IMAGE_LAYOUT_GENERAL, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL);
  } else {
    // DLSS-SR: populate jitter-free surface + sky motion in RG16F (rrPrep already did this for RR).
    rrMotion->transition(cmd, VK_IMAGE_LAYOUT_UNDEFINED, VK_IMAGE_LAYOUT_GENERAL);
    dlssMotionPass.pipeline->bind(cmd);
    VkDescriptorSet sets[] = {globalSet, dlssMotionSet};
    vkCmdBindDescriptorSets(cmd, VK_PIPELINE_BIND_POINT_COMPUTE, dlssMotionPass.layout, 0, 2, sets, 0, nullptr);
    vkCmdDispatch(cmd, groups(renderSize.width, 8), groups(renderSize.height, 8), 1);
    fullBarrier(cmd);
  }

  dlssColor->transition(cmd, VK_IMAGE_LAYOUT_GENERAL, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL);
  rrMotion->transition(cmd, VK_IMAGE_LAYOUT_GENERAL, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL);
  depth->transition(cmd, VK_IMAGE_LAYOUT_DEPTH_READ_ONLY_OPTIMAL, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL);
  hdr->transition(cmd, VK_IMAGE_LAYOUT_UNDEFINED, VK_IMAGE_LAYOUT_GENERAL);

  DlssRR::EvalInputs inputs{};
  inputs.color = dlssColor.get();
  inputs.output = hdr.get();
  inputs.diffuseAlbedo = useRR ? albedo.get() : nullptr;
  inputs.specularAlbedo = useRR ? rrSpecular.get() : nullptr;
  inputs.normalsRoughness = useRR ? rrNormalRoughness.get() : nullptr;
  inputs.depth = depth.get();
  inputs.motionVectors = rrMotion.get();
  inputs.jitterOffset = jitterOffset;
  // gMotion stores (uv_now - uv_prev); DLSS wants render-pixel delta (pixel_prev - pixel_now) = -motion * renderSize.
  inputs.mvScale = {-static_cast<float>(renderSize.width), -static_cast<float>(renderSize.height)};
  inputs.frameTimeMs = frameTimeMs;
  inputs.reset = reset;

  if (!dlss || !dlss->evaluate(cmd, inputs)) {
    static bool loggedFailure = false;
    if (!loggedFailure) {
      std::cerr << "DLSS: evaluate failed, blitting render input to HDR" << std::endl;
      loggedFailure = true;
    }
    dlssColor->transition(cmd, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL, VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL);
    hdr->transition(cmd, VK_IMAGE_LAYOUT_GENERAL, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL);
    VkImageBlit blit{};
    blit.srcSubresource = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 0, 1};
    blit.srcOffsets[1] = {static_cast<int32_t>(renderSize.width), static_cast<int32_t>(renderSize.height), 1};
    blit.dstSubresource = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 0, 1};
    blit.dstOffsets[1] = {static_cast<int32_t>(displaySize.width), static_cast<int32_t>(displaySize.height), 1};
    vkCmdBlitImage(cmd, dlssColor->image(), VK_IMAGE_LAYOUT_TRANSFER_SRC_OPTIMAL, hdr->image(),
                   VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, 1, &blit, VK_FILTER_LINEAR);
    hdr->transition(cmd, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, VK_IMAGE_LAYOUT_GENERAL);
  }
  fullBarrier(cmd);
}

void DeferredRenderer::weather(VkCommandBuffer cmd, VkDescriptorSet globalSet, int frameIndex, const void *data) {
  std::memcpy(weatherBuffers[frameIndex]->getMappedMemory(), data, WEATHER_DATA_BYTES);
  weatherPass.pipeline->bind(cmd);
  VkDescriptorSet sets[] = {globalSet, weatherSets[frameIndex][dlssActive() ? 1 : 0]};
  vkCmdBindDescriptorSets(cmd, VK_PIPELINE_BIND_POINT_COMPUTE, weatherPass.layout, 0, 2, sets, 0, nullptr);
  vkCmdDispatch(cmd, groups(hdrSize.width, 8), groups(hdrSize.height, 8), 1);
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
    const VkExtent2D src = i == 0 ? hdrSize : bloom[i - 1]->extent();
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
  CompositePush push{bloomStrength, static_cast<float>(BLOOM_LEVELS), debugView,
                     hdrSize.width != displaySize.width || hdrSize.height != displaySize.height ? 1 : 0};
  vkCmdPushConstants(cmd, compositeLayout, VK_SHADER_STAGE_COMPUTE_BIT | VK_SHADER_STAGE_FRAGMENT_BIT, 0, sizeof(push),
                     &push);
  vkCmdDraw(cmd, 3, 1, 0, 0);
}

} // namespace lve
