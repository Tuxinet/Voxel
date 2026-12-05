#pragma once

#include "lve_buffer.hpp"
#include "lve_descriptors.hpp"
#include "lve_device.hpp"
#include "lve_image.hpp"
#include "lve_pipeline.hpp"

// std
#include <array>
#include <memory>
#include <vector>

namespace lve {

// The frame's render targets and screen-space passes:
//   G-buffer (opaque chunks) -> lighting (compute, HDR) -> forward translucent into HDR ->
//   auto exposure + bloom (compute) -> composite into the swapchain pass (tonemap), then ImGui.
//
// All targets are single-buffered: passes are separated by barriers, and barriers order work
// across frames on the same queue too. Recreated (after vkDeviceWaitIdle) when the size changes.
class DeferredRenderer {
public:
  static constexpr VkFormat ALBEDO_FORMAT = VK_FORMAT_R8G8B8A8_UNORM; // rgb albedo, a = AO
  static constexpr VkFormat LIGHT_FORMAT = VK_FORMAT_R8G8B8A8_UNORM;  // sky, block r, g, b
  static constexpr VkFormat NORMAL_FORMAT = VK_FORMAT_R8G8B8A8_UINT;  // normal index, block id
  static constexpr VkFormat MOTION_FORMAT = VK_FORMAT_R16G16B16A16_SFLOAT; // uv motion, previous view depth
  static constexpr VkFormat DEPTH_FORMAT = VK_FORMAT_D32_SFLOAT;
  static constexpr VkFormat HDR_FORMAT = VK_FORMAT_R16G16B16A16_SFLOAT;
  static constexpr int BLOOM_LEVELS = 6;

  // globalSetLayout: set 0 of lighting/exposure (the frame UBO); materialSetLayout: set 2 of
  // lighting (block materials); swapChainRenderPass: where composite() draws.
  // rtSceneSetLayout: RtScene's set (set 3 of the RT passes), or VK_NULL_HANDLE without ray tracing.
  DeferredRenderer(LveDevice &device, VkDescriptorSetLayout globalSetLayout, VkDescriptorSetLayout materialSetLayout,
                   VkRenderPass swapChainRenderPass, VkDescriptorSetLayout rtSceneSetLayout = VK_NULL_HANDLE);
  ~DeferredRenderer();
  DeferredRenderer(const DeferredRenderer &) = delete;
  DeferredRenderer &operator=(const DeferredRenderer &) = delete;

  static std::vector<VkFormat> gBufferFormats() { return {ALBEDO_FORMAT, LIGHT_FORMAT, NORMAL_FORMAT, MOTION_FORMAT}; }

  // (Re)creates the targets if the size changed. Call before recording a frame.
  void resize(VkExtent2D extent);
  VkExtent2D extent() const { return size; }

  // Projects this frame's sky onto spherical harmonics (global set binding 2) for ambient light.
  void skyIrradiance(VkCommandBuffer cmd, VkDescriptorSet globalSet);
  void beginGBuffer(VkCommandBuffer cmd);
  void endGBuffer(VkCommandBuffer cmd);
  void lighting(VkCommandBuffer cmd, VkDescriptorSet globalSet, VkDescriptorSet materialSet);

  // Ray-traced lighting (instead of lighting()): trace -> temporal accumulation -> a-trous ->
  // resolve into HDR.
  struct RtSettings {
    int mode = 0;          // 0 hybrid, 1 path traced
    int bounces = 3;       // path traced
    int samples = 1;       // path traced
    float alphaMin = 0.1f; // temporal blend floor (0: accumulate forever, reference mode)
    bool reset = false;    // drop the history (camera cut, reference restart)
    bool denoise = true;
    float sunCone = 0.02f; // radians
    bool restir = true;    // block light at primary surfaces from ReSTIR reservoirs
  };
  void rayTracedLighting(VkCommandBuffer cmd, VkDescriptorSet globalSet, VkDescriptorSet materialSet,
                         VkDescriptorSet rtSceneSet, const RtSettings &rt);
  void beginForward(VkCommandBuffer cmd); // HDR colour + G-buffer depth (read-only)
  void endForward(VkCommandBuffer cmd);
  void postProcess(VkCommandBuffer cmd, VkDescriptorSet globalSet, float deltaTime);
  // Inside the swapchain render pass.
  void composite(VkCommandBuffer cmd, float bloomStrength, int debugView);

private:
  struct Pass {
    std::unique_ptr<LveDescriptorSetLayout> setLayout;
    VkPipelineLayout layout = VK_NULL_HANDLE;
    std::unique_ptr<LveComputePipeline> pipeline;
  };

  void createSamplers();
  void createPasses(VkDescriptorSetLayout globalSetLayout, VkDescriptorSetLayout materialSetLayout,
                    VkRenderPass swapChainRenderPass);
  void createTargets();
  void writeDescriptors();
  VkPipelineLayout makeLayout(std::vector<VkDescriptorSetLayout> sets, uint32_t pushConstantSize);
  void setViewport(VkCommandBuffer cmd);

  LveDevice &lveDevice;
  VkExtent2D size{0, 0};

  VkSampler nearestSampler = VK_NULL_HANDLE;
  VkSampler linearSampler = VK_NULL_HANDLE;
  std::unique_ptr<LveDescriptorPool> pool;

  std::unique_ptr<LveImage> albedo, light, normal, motion, depth, hdr;
  std::vector<std::unique_ptr<LveImage>> bloom; // half size, then halving
  std::unique_ptr<LveBuffer> exposureBuffer;     // adapted luminance, exposure
  bool exposureInitialized = false;

  Pass lightingPass, exposurePass, bloomDownPass, bloomUpPass, skyShPass;
  VkDescriptorSet lightingSet = VK_NULL_HANDLE, exposureSet = VK_NULL_HANDLE;
  std::array<VkDescriptorSet, BLOOM_LEVELS> bloomDownSets{}, bloomUpSets{};

  // Ray tracing (only with an RtScene)
  bool rtEnabled = false;
  std::unique_ptr<LveImage> rawLight, filterA, filterB;
  std::array<std::unique_ptr<LveImage>, 2> history, geometry, moments; // ping-pong by frame parity
  std::array<std::unique_ptr<LveImage>, 2> reservoirLight, reservoirData; // ReSTIR, ping-pong
  std::unique_ptr<LveImage> reservoirLightTemp, reservoirDataTemp;
  Pass rtTrace, rtTemporal, rtAtrous, rtResolve, rtRestirTemporal, rtRestirSpatial; // rtTrace.setLayout is shared
  std::array<VkDescriptorSet, 2> rtSets{};                     // [parity]: history[parity] is "current"
  int rtParity = 0;
  bool rtHistoryValid = false;

  std::unique_ptr<LveDescriptorSetLayout> compositeSetLayout;
  VkPipelineLayout compositeLayout = VK_NULL_HANDLE;
  std::unique_ptr<LvePipeline> compositePipeline;
  VkDescriptorSet compositeSet = VK_NULL_HANDLE;
};

} // namespace lve
