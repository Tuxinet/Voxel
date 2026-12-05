#pragma once

#include "engine/lve_device.hpp"
#include "engine/lve_image.hpp"

// libs
#include <glm/glm.hpp>

// std
#include <cstdint>

namespace lve {

enum class DlssQuality : int {
  Off = 0,
  DLAA = 1,
  Quality = 2,
  Balanced = 3,
  Performance = 4,
  UltraPerformance = 5,
};

// Wrapper around NVIDIA NGX DLSS Super Resolution (DLSS-SR) and DLSS Ray Reconstruction
// (DLSS-RR). Compiles to an unavailable stub when built without external/dlss.
class DlssRR {
public:
  struct EvalInputs {
    const LveImage *color = nullptr;            // linear HDR at renderExtent, SHADER_READ_ONLY_OPTIMAL
    const LveImage *output = nullptr;           // linear HDR at displayExtent, GENERAL (STORAGE_BIT)
    const LveImage *diffuseAlbedo = nullptr;    // RR only: linear RGB, sky = (0.5, 0.5, 0.5), SHADER_READ_ONLY_OPTIMAL
    const LveImage *specularAlbedo = nullptr;   // RR only: linear RGB, SHADER_READ_ONLY_OPTIMAL
    const LveImage *normalsRoughness = nullptr; // RR only: world normal xyz + roughness w, SHADER_READ_ONLY_OPTIMAL
    const LveImage *depth = nullptr;            // hardware depth (0 near..1 far), SHADER_READ_ONLY_OPTIMAL
    const LveImage *motionVectors = nullptr;    // jitter-free 2D motion at renderExtent, SHADER_READ_ONLY_OPTIMAL
    glm::vec2 jitterOffset{0.f};                // pixel-space jitter offset in [-0.5, 0.5]
    glm::vec2 mvScale{1.f};                     // converts motionVectors.xy to render-pixel offset (cur -> prev)
    float frameTimeMs = 16.67f;
    bool reset = false;
  };

  explicit DlssRR(LveDevice &device);
  ~DlssRR();

  DlssRR(const DlssRR &) = delete;
  DlssRR &operator=(const DlssRR &) = delete;

  bool isSRAvailable() const { return srAvailable_; }
  bool isRRAvailable() const { return rrAvailable_; }
  bool isAvailable() const { return srAvailable_ || rrAvailable_; }
  bool isReady() const { return handle_ != nullptr; }
  bool isActiveRR() const { return handle_ != nullptr && activeUseRR_; }
  VkExtent2D renderExtent() const { return renderExtent_; }
  VkExtent2D displayExtent() const { return displayExtent_; }

  // Optimal render resolution for `displayExtent` and `quality` (returns displayExtent for Off/DLAA).
  VkExtent2D queryRenderExtent(VkExtent2D displayExtent, DlssQuality quality, bool useRR) const;

  // Creates or recreates the active DLSS-SR or DLSS-RR feature when resolution/mode changes.
  // Caller must ensure no command buffer referencing the previous feature is in flight.
  void configure(VkExtent2D displayExtent, VkExtent2D renderExtent, DlssQuality quality, bool useRR);

  // Records DLSS-SR or DLSS-RR evaluation into `cmd`. Returns false if not ready or failed.
  bool evaluate(VkCommandBuffer cmd, const EvalInputs &inputs);

  // Halton(2, 3) sub-pixel jitter in [-0.5, 0.5] pixels over `phases` phases (at least 32).
  static glm::vec2 haltonJitter(uint32_t frameIndex, uint32_t phases = 32);
  // Recommended jitter phase count for an upscale ratio (NVIDIA DLSS Guide 3.7.1.1).
  static uint32_t jitterPhases(VkExtent2D renderExtent, VkExtent2D displayExtent);

private:
  void releaseFeature();

  LveDevice &lveDevice;
  bool srAvailable_ = false;
  bool rrAvailable_ = false;
  bool activeUseRR_ = false;
  DlssQuality activeQuality_ = DlssQuality::Off;
  VkExtent2D displayExtent_{0, 0};
  VkExtent2D renderExtent_{0, 0};
  void *capParams_ = nullptr; // NVSDK_NGX_Parameter* (capability queries & optimal settings)
  void *params_ = nullptr;    // NVSDK_NGX_Parameter* (feature create & eval)
  void *handle_ = nullptr;    // NVSDK_NGX_Handle*
};

} // namespace lve
