#pragma once

#include "dlss_rr.hpp"
#include "engine/gpu_profiler.hpp"
#include "engine/lve_buffer.hpp"
#include "engine/lve_descriptors.hpp"
#include "engine/lve_device.hpp"
#include "engine/lve_image.hpp"
#include "engine/lve_pipeline.hpp"

// std
#include <array>
#include <memory>
#include <vector>

namespace lve {

// The frame's render targets and screen-space passes:
//   G-buffer (opaque chunks) -> atmosphere (low-res clouds + mist, raster) -> lighting (compute, HDR) -> forward translucent into HDR ->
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
  // Clouds + mist are marched at the display size / this, per axis: at least 4, more on big displays so the
  // cost stays about the same (they're too soft for it to show).
  static uint32_t atmosphereDivisor(VkExtent2D display);

  // globalSetLayout: set 0 of lighting/exposure (the frame UBO); materialSetLayout: set 2 of
  // lighting (block materials); swapChainRenderPass: where composite() draws.
  // rtSceneSetLayout: RtScene's set (set 3 of the RT passes), or VK_NULL_HANDLE without ray tracing.
  DeferredRenderer(LveDevice &device, VkDescriptorSetLayout globalSetLayout, VkDescriptorSetLayout materialSetLayout,
                   VkRenderPass swapChainRenderPass, VkDescriptorSetLayout rtSceneSetLayout = VK_NULL_HANDLE);
  ~DeferredRenderer();
  DeferredRenderer(const DeferredRenderer &) = delete;
  DeferredRenderer &operator=(const DeferredRenderer &) = delete;

  // Motion vectors are only read by ray tracing and DLSS, both only on GPUs from vendors that have them.
  static bool writesMotion(const LveDevice &device) {
    return device.rayTracingSupported() || device.properties.vendorID == 0x10DE;
  }
  // Blend state per G-buffer target: plain writes, and none to an unused motion target.
  static std::vector<VkPipelineColorBlendAttachmentState> gBufferBlend(const LveDevice &device);
  static std::vector<VkFormat> gBufferFormats() { return {ALBEDO_FORMAT, LIGHT_FORMAT, NORMAL_FORMAT, MOTION_FORMAT}; }

  // (Re)creates the targets and active DLSS feature if display size or DLSS mode changed.
  // renderScale: without DLSS, everything up to the tonemap runs at this fraction of the display size.
  // Returns true if resolution or DLSS mode changed (caller should reset temporal history).
  bool configure(VkExtent2D displayExtent, DlssQuality quality = DlssQuality::Off, bool wantRR = false,
                 float renderScale = 1.f);
  VkExtent2D displayExtent() const { return displaySize; }
  VkExtent2D renderExtent() const { return renderSize; }
  // atmosphere()'s images for the translucent shader (global set bindings 4 and 5); change with configure().
  VkDescriptorImageInfo cloudReflectionInfo() const {
    return {linearSampler, cloudReflection->view(), VK_IMAGE_LAYOUT_GENERAL};
  }
  VkDescriptorImageInfo mistInfo() const { return {linearSampler, mistLow->view(), VK_IMAGE_LAYOUT_GENERAL}; }
  bool dlssSRAvailable() const { return dlss && dlss->isSRAvailable(); }
  bool dlssRRAvailable() const { return rtEnabled && dlss && dlss->isRRAvailable(); }
  bool dlssActive() const { return dlssTargetsBound && dlss && dlss->isReady(); }
  bool dlssRRActive() const { return dlssActive() && dlss->isActiveRR(); }

  // Projects this frame's sky onto spherical harmonics (global set binding 2) for ambient light.
  void skyIrradiance(VkCommandBuffer cmd, VkDescriptorSet globalSet);
  void beginGBuffer(VkCommandBuffer cmd);
  void endGBuffer(VkCommandBuffer cmd);
  // Low-resolution cloud + mist marches lighting() upsamples. Between endGBuffer() and lighting().
  void atmosphere(VkCommandBuffer cmd, VkDescriptorSet globalSet);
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
    bool dlssRR = false;   // NVIDIA DLSS Ray Reconstruction (skips temporal/a-trous, preps RR inputs)
  };
  void rayTracedLighting(VkCommandBuffer cmd, VkDescriptorSet globalSet, VkDescriptorSet materialSet,
                         VkDescriptorSet rtSceneSet, const RtSettings &rt, GpuProfiler *profiler = nullptr);
  // Forward translucent pass into the render-res HDR buffer (dlssColor when DLSS is active, else hdr).
  void beginForward(VkCommandBuffer cmd);
  void endForward(VkCommandBuffer cmd);
  // Runs DLSS-SR or DLSS-RR from render-res dlssColor into display-res hdr.
  void runDLSS(VkCommandBuffer cmd, VkDescriptorSet globalSet, glm::vec2 jitterOffset, float frameTimeMs, bool reset);
  // Rain streaks + lightning bolts into display-res hdr (weather.comp), before postProcess.
  // `data`: WeatherGpuData (WEATHER_DATA_BYTES). Skipped when nothing is visible.
  static constexpr size_t WEATHER_DATA_BYTES = 32 + 24 * 16 + 384 * 32 + 64 * 64 * 4;
  void weather(VkCommandBuffer cmd, VkDescriptorSet globalSet, int frameIndex, const void *data);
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
  void setViewport(VkCommandBuffer cmd, VkExtent2D extent);

  LveDevice &lveDevice;
  VkExtent2D displaySize{0, 0};
  VkExtent2D renderSize{0, 0};
  VkExtent2D hdrSize{0, 0}; // hdr + bloom: display size with DLSS, else render size
  bool dlssTargetsBound = false;
  bool configuredRR = false;
  DlssQuality configuredQuality = DlssQuality::Off;

  VkSampler nearestSampler = VK_NULL_HANDLE;
  VkSampler linearSampler = VK_NULL_HANDLE;
  std::unique_ptr<LveDescriptorPool> pool;

  // Render-resolution G-buffer & DLSS inputs; display-resolution HDR & bloom.
  std::unique_ptr<LveImage> albedo, light, normal, motion, depth, dlssColor, rrMotion, hdr;
  std::unique_ptr<LveImage> cloudLow, cloudReflection, mistLow, mistDistanceLow; // atmosphere()
  std::vector<std::unique_ptr<LveImage>> bloom; // half display size, then halving
  std::unique_ptr<LveBuffer> exposureBuffer;     // adapted luminance, exposure
  bool exposureInitialized = false;

  std::unique_ptr<DlssRR> dlss;
  Pass lightingPass, atmospherePass, exposurePass, bloomDownPass, bloomUpPass, skyShPass, dlssMotionPass;
  VkDescriptorSet lightingSet = VK_NULL_HANDLE, atmosphereSet = VK_NULL_HANDLE, exposureSet = VK_NULL_HANDLE, dlssMotionSet = VK_NULL_HANDLE;
  std::array<VkDescriptorSet, BLOOM_LEVELS> bloomDownSets{}, bloomUpSets{};
  // Weather: per frame in flight a host-visible data buffer, and sets for both depth layouts
  // ([0] after the forward pass, [1] after DLSS).
  Pass weatherPass;
  std::array<std::unique_ptr<LveBuffer>, 2> weatherBuffers;
  std::array<std::array<VkDescriptorSet, 2>, 2> weatherSets{};

  // Ray tracing (only with an RtScene)
  bool rtEnabled = false;
  std::unique_ptr<LveImage> rawLight, filterA, filterB;
  std::array<std::unique_ptr<LveImage>, 2> history, geometry, moments; // ping-pong by frame parity
  std::array<std::unique_ptr<LveImage>, 2> reservoirLight, reservoirData; // ReSTIR, ping-pong
  std::unique_ptr<LveImage> reservoirLightTemp, reservoirDataTemp;
  // DLSS Ray Reconstruction extra guide buffers (created when rtEnabled)
  std::unique_ptr<LveImage> rrNormalRoughness, rrSpecular;
  bool rrSpecularCleared = false;
  Pass rtTrace, rtTemporal, rtAtrous, rtResolve, rtRestirTemporal, rtRestirSpatial, rrPrep; // rtTrace.setLayout is shared
  std::array<VkDescriptorSet, 2> rtSets{};                     // [parity]: history[parity] is "current"
  int rtParity = 0;
  bool rtHistoryValid = false;

  std::unique_ptr<LveDescriptorSetLayout> compositeSetLayout;
  VkPipelineLayout compositeLayout = VK_NULL_HANDLE;
  std::unique_ptr<LvePipeline> compositePipeline;
  VkDescriptorSet compositeSet = VK_NULL_HANDLE;
};

} // namespace lve
