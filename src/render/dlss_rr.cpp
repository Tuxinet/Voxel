#include "dlss_rr.hpp"

// std
#include <algorithm>
#include <cmath>
#include <cstdlib>
#include <iostream>

#if LVE_HAS_DLSS_RR
#include <nvsdk_ngx_vk.h>
#include <nvsdk_ngx_helpers_vk.h>
#include <nvsdk_ngx_helpers_dlssd_vk.h>
#endif

namespace lve {

namespace {
float halton(uint32_t index, uint32_t base) {
  float f = 1.f;
  float r = 0.f;
  while (index > 0) {
    f /= static_cast<float>(base);
    r += f * static_cast<float>(index % base);
    index /= base;
  }
  return r;
}

float fallbackScale(DlssQuality quality) {
  switch (quality) {
  case DlssQuality::Quality:
    return 1.f / 1.5f;
  case DlssQuality::Balanced:
    return 0.58f;
  case DlssQuality::Performance:
    return 0.50f;
  case DlssQuality::UltraPerformance:
    return 1.f / 3.f;
  case DlssQuality::Off:
  case DlssQuality::DLAA:
  default:
    return 1.f;
  }
}

#if LVE_HAS_DLSS_RR
NVSDK_NGX_PerfQuality_Value toNgxQuality(DlssQuality quality) {
  switch (quality) {
  case DlssQuality::Quality:
    return NVSDK_NGX_PerfQuality_Value_MaxQuality;
  case DlssQuality::Balanced:
    return NVSDK_NGX_PerfQuality_Value_Balanced;
  case DlssQuality::Performance:
    return NVSDK_NGX_PerfQuality_Value_MaxPerf;
  case DlssQuality::UltraPerformance:
    return NVSDK_NGX_PerfQuality_Value_UltraPerformance;
  case DlssQuality::DLAA:
  case DlssQuality::Off:
  default:
    return NVSDK_NGX_PerfQuality_Value_DLAA;
  }
}

const char *rrPresetKey(DlssQuality quality) {
  switch (quality) {
  case DlssQuality::Quality:
    return NVSDK_NGX_Parameter_RayReconstruction_Hint_Render_Preset_Quality;
  case DlssQuality::Balanced:
    return NVSDK_NGX_Parameter_RayReconstruction_Hint_Render_Preset_Balanced;
  case DlssQuality::Performance:
    return NVSDK_NGX_Parameter_RayReconstruction_Hint_Render_Preset_Performance;
  case DlssQuality::UltraPerformance:
    return NVSDK_NGX_Parameter_RayReconstruction_Hint_Render_Preset_UltraPerformance;
  case DlssQuality::DLAA:
  case DlssQuality::Off:
  default:
    return NVSDK_NGX_Parameter_RayReconstruction_Hint_Render_Preset_DLAA;
  }
}

const char *srPresetKey(DlssQuality quality) {
  switch (quality) {
  case DlssQuality::Quality:
    return NVSDK_NGX_Parameter_DLSS_Hint_Render_Preset_Quality;
  case DlssQuality::Balanced:
    return NVSDK_NGX_Parameter_DLSS_Hint_Render_Preset_Balanced;
  case DlssQuality::Performance:
    return NVSDK_NGX_Parameter_DLSS_Hint_Render_Preset_Performance;
  case DlssQuality::UltraPerformance:
    return NVSDK_NGX_Parameter_DLSS_Hint_Render_Preset_UltraPerformance;
  case DlssQuality::DLAA:
  case DlssQuality::Off:
  default:
    return NVSDK_NGX_Parameter_DLSS_Hint_Render_Preset_DLAA;
  }
}

const char *qualityName(DlssQuality quality) {
  switch (quality) {
  case DlssQuality::DLAA:
    return "DLAA";
  case DlssQuality::Quality:
    return "Quality";
  case DlssQuality::Balanced:
    return "Balanced";
  case DlssQuality::Performance:
    return "Performance";
  case DlssQuality::UltraPerformance:
    return "Ultra Performance";
  case DlssQuality::Off:
  default:
    return "Off";
  }
}

NVSDK_NGX_Resource_VK makeImageResource(const LveImage &img, bool readWrite) {
  VkImageSubresourceRange range{};
  range.aspectMask = img.description().aspect;
  range.baseMipLevel = 0;
  range.levelCount = img.description().mipLevels;
  range.baseArrayLayer = 0;
  range.layerCount = img.description().layers;
  return NVSDK_NGX_Create_ImageView_Resource_VK(img.view(), img.image(), range, img.format(), img.extent().width,
                                                img.extent().height, readWrite);
}

bool checkFeatureAvailable(NVSDK_NGX_Parameter *cap, const char *availKey, const char *needsUpdateKey,
                           const char *initResKey, const char *label) {
  int needsUpdate = 0;
  if (NVSDK_NGX_SUCCEED(cap->Get(needsUpdateKey, &needsUpdate)) && needsUpdate) {
    std::cout << label << ": driver update required" << std::endl;
    return false;
  }
  int available = 0;
  if (NVSDK_NGX_FAILED(cap->Get(availKey, &available)) || !available) {
    std::cout << label << ": not available" << std::endl;
    return false;
  }
  int initResult = 1;
  if (NVSDK_NGX_SUCCEED(cap->Get(initResKey, &initResult)) && !initResult) {
    std::cout << label << ": denied/init failed by NGX" << std::endl;
    return false;
  }
  std::cout << label << ": available" << std::endl;
  return true;
}
#endif
} // namespace

glm::vec2 DlssRR::haltonJitter(uint32_t frameIndex, uint32_t phases) {
  const uint32_t count = std::max(phases, 1u);
  const uint32_t phase = (frameIndex % count) + 1u;
  return {halton(phase, 2u) - 0.5f, halton(phase, 3u) - 0.5f};
}

uint32_t DlssRR::jitterPhases(VkExtent2D renderExtent, VkExtent2D displayExtent) {
  if (renderExtent.width == 0 || displayExtent.width <= renderExtent.width)
    return 32u;
  const float scale = static_cast<float>(displayExtent.width) / static_cast<float>(renderExtent.width);
  return std::max(32u, static_cast<uint32_t>(std::ceil(8.f * scale * scale)));
}

DlssRR::DlssRR(LveDevice &device) : lveDevice{device} {
#if LVE_HAS_DLSS_RR
  if (!lveDevice.ngxInitialized())
    return;

  NVSDK_NGX_Parameter *capParams = nullptr;
  NVSDK_NGX_Result res = NVSDK_NGX_VULKAN_GetCapabilityParameters(&capParams);
  if (NVSDK_NGX_FAILED(res) || !capParams) {
    std::cout << "DLSS: GetCapabilityParameters failed (0x" << std::hex << static_cast<uint32_t>(res) << std::dec
              << ")" << std::endl;
    return;
  }

  srAvailable_ = checkFeatureAvailable(capParams, NVSDK_NGX_Parameter_SuperSampling_Available,
                                       NVSDK_NGX_Parameter_SuperSampling_NeedsUpdatedDriver,
                                       NVSDK_NGX_Parameter_SuperSampling_FeatureInitResult, "DLSS-SR");
  rrAvailable_ = checkFeatureAvailable(capParams, NVSDK_NGX_Parameter_SuperSamplingDenoising_Available,
                                       NVSDK_NGX_Parameter_SuperSamplingDenoising_NeedsUpdatedDriver,
                                       NVSDK_NGX_Parameter_SuperSamplingDenoising_FeatureInitResult, "DLSS-RR");

  if (!srAvailable_ && !rrAvailable_) {
    NVSDK_NGX_VULKAN_DestroyParameters(capParams);
    return;
  }

  NVSDK_NGX_Parameter *evalParams = nullptr;
  res = NVSDK_NGX_VULKAN_AllocateParameters(&evalParams);
  if (NVSDK_NGX_FAILED(res) || !evalParams) {
    std::cout << "DLSS: AllocateParameters failed (0x" << std::hex << static_cast<uint32_t>(res) << std::dec << ")"
              << std::endl;
    NVSDK_NGX_VULKAN_DestroyParameters(capParams);
    srAvailable_ = rrAvailable_ = false;
    return;
  }

  capParams_ = capParams;
  params_ = evalParams;
#else
  (void)lveDevice;
#endif
}

DlssRR::~DlssRR() {
#if LVE_HAS_DLSS_RR
  releaseFeature();
  if (params_) {
    NVSDK_NGX_VULKAN_DestroyParameters(static_cast<NVSDK_NGX_Parameter *>(params_));
    params_ = nullptr;
  }
  if (capParams_) {
    NVSDK_NGX_VULKAN_DestroyParameters(static_cast<NVSDK_NGX_Parameter *>(capParams_));
    capParams_ = nullptr;
  }
#endif
}

void DlssRR::releaseFeature() {
#if LVE_HAS_DLSS_RR
  if (handle_) {
    NVSDK_NGX_VULKAN_ReleaseFeature(static_cast<NVSDK_NGX_Handle *>(handle_));
    handle_ = nullptr;
  }
  displayExtent_ = {0, 0};
  renderExtent_ = {0, 0};
  activeQuality_ = DlssQuality::Off;
  activeUseRR_ = false;
#endif
}

VkExtent2D DlssRR::queryRenderExtent(VkExtent2D displayExtent, DlssQuality quality, bool useRR) const {
  if (quality == DlssQuality::Off || quality == DlssQuality::DLAA || displayExtent.width < 64 ||
      displayExtent.height < 32)
    return displayExtent;

#if LVE_HAS_DLSS_RR
  if (capParams_ && (useRR ? rrAvailable_ : srAvailable_)) {
    auto *cap = static_cast<NVSDK_NGX_Parameter *>(capParams_);
    void *callback = nullptr;
    const char *cbKey =
        useRR ? NVSDK_NGX_Parameter_DLSSDOptimalSettingsCallback : NVSDK_NGX_Parameter_DLSSOptimalSettingsCallback;
    NVSDK_NGX_Parameter_GetVoidPointer(cap, cbKey, &callback);
    if (!callback && useRR) // fall back to SR optimal settings callback (same scaling ratios)
      NVSDK_NGX_Parameter_GetVoidPointer(cap, NVSDK_NGX_Parameter_DLSSOptimalSettingsCallback, &callback);
    if (callback) {
      NVSDK_NGX_Parameter_SetUI(cap, NVSDK_NGX_Parameter_Width, displayExtent.width);
      NVSDK_NGX_Parameter_SetUI(cap, NVSDK_NGX_Parameter_Height, displayExtent.height);
      NVSDK_NGX_Parameter_SetI(cap, NVSDK_NGX_Parameter_PerfQualityValue, toNgxQuality(quality));
      NVSDK_NGX_Parameter_SetI(cap, NVSDK_NGX_Parameter_RTXValue, 0);
      auto fn = reinterpret_cast<PFN_NVSDK_NGX_DLSS_GetOptimalSettingsCallback>(callback);
      if (NVSDK_NGX_SUCCEED(fn(cap))) {
        unsigned int optW = 0, optH = 0;
        NVSDK_NGX_Parameter_GetUI(cap, NVSDK_NGX_Parameter_OutWidth, &optW);
        NVSDK_NGX_Parameter_GetUI(cap, NVSDK_NGX_Parameter_OutHeight, &optH);
        if (optW >= 64 && optH >= 32)
          return {std::min(optW, displayExtent.width), std::min(optH, displayExtent.height)};
      }
    }
  }
#else
  (void)useRR;
#endif

  const float s = fallbackScale(quality);
  const uint32_t w = std::clamp(static_cast<uint32_t>(std::round(displayExtent.width * s)), 64u, displayExtent.width);
  const uint32_t h =
      std::clamp(static_cast<uint32_t>(std::round(displayExtent.height * s)), 32u, displayExtent.height);
  return {w, h};
}

void DlssRR::configure(VkExtent2D displayExtent, VkExtent2D renderExtent, DlssQuality quality, bool useRR) {
#if LVE_HAS_DLSS_RR
  const bool featureAvail = useRR ? rrAvailable_ : srAvailable_;
  const DlssQuality effectiveQuality = (useRR && quality == DlssQuality::Off) ? DlssQuality::DLAA : quality;
  if (!featureAvail || !params_ || effectiveQuality == DlssQuality::Off || displayExtent.width < 64 ||
      displayExtent.height < 32 || renderExtent.width < 64 || renderExtent.height < 32) {
    releaseFeature();
    return;
  }
  if (handle_ && activeUseRR_ == useRR && activeQuality_ == effectiveQuality &&
      displayExtent.width == displayExtent_.width && displayExtent.height == displayExtent_.height &&
      renderExtent.width == renderExtent_.width && renderExtent.height == renderExtent_.height) {
    return;
  }

  releaseFeature();

  auto *params = static_cast<NVSDK_NGX_Parameter *>(params_);
  params->Reset();

  NVSDK_NGX_Handle *newHandle = nullptr;
  NVSDK_NGX_Result res = NVSDK_NGX_Result_Fail;
  VkCommandBuffer cmd = lveDevice.beginSingleTimeCommands();

  if (useRR) {
    unsigned int preset = NVSDK_NGX_RayReconstruction_Hint_Render_Preset_Default;
    if (const char *p = std::getenv("VOXEL_DLSS_PRESET")) {
      if (p[0] == 'D' || p[0] == 'd')
        preset = NVSDK_NGX_RayReconstruction_Hint_Render_Preset_D;
      else if (p[0] == 'E' || p[0] == 'e')
        preset = NVSDK_NGX_RayReconstruction_Hint_Render_Preset_E;
      else if (p[0] == 'F' || p[0] == 'f')
        preset = NVSDK_NGX_RayReconstruction_Hint_Render_Preset_F;
    }
    NVSDK_NGX_Parameter_SetUI(params, rrPresetKey(effectiveQuality), preset);

    NVSDK_NGX_DLSSD_Create_Params createParams{};
    createParams.InDenoiseMode = NVSDK_NGX_DLSS_Denoise_Mode_DLUnified;
    createParams.InRoughnessMode = NVSDK_NGX_DLSS_Roughness_Mode_Packed;
    createParams.InUseHWDepth = NVSDK_NGX_DLSS_Depth_Type_HW;
    createParams.InWidth = renderExtent.width;
    createParams.InHeight = renderExtent.height;
    createParams.InTargetWidth = displayExtent.width;
    createParams.InTargetHeight = displayExtent.height;
    createParams.InPerfQualityValue = toNgxQuality(effectiveQuality);
    createParams.InFeatureCreateFlags = NVSDK_NGX_DLSS_Feature_Flags_IsHDR | NVSDK_NGX_DLSS_Feature_Flags_DepthInverted |
                                        NVSDK_NGX_DLSS_Feature_Flags_MVLowRes;
    createParams.InEnableOutputSubrects = false;

    res = NGX_VULKAN_CREATE_DLSSD_EXT1(lveDevice.device(), cmd, 1, 1, &newHandle, params, &createParams);
  } else {
    unsigned int preset = NVSDK_NGX_DLSS_Hint_Render_Preset_Default;
    if (const char *p = std::getenv("VOXEL_DLSS_PRESET")) {
      if (p[0] == 'J' || p[0] == 'j')
        preset = NVSDK_NGX_DLSS_Hint_Render_Preset_J;
      else if (p[0] == 'K' || p[0] == 'k')
        preset = NVSDK_NGX_DLSS_Hint_Render_Preset_K;
      else if (p[0] == 'L' || p[0] == 'l')
        preset = NVSDK_NGX_DLSS_Hint_Render_Preset_L;
      else if (p[0] == 'M' || p[0] == 'm')
        preset = NVSDK_NGX_DLSS_Hint_Render_Preset_M;
    }
    NVSDK_NGX_Parameter_SetUI(params, srPresetKey(effectiveQuality), preset);

    NVSDK_NGX_DLSS_Create_Params createParams{};
    createParams.Feature.InWidth = renderExtent.width;
    createParams.Feature.InHeight = renderExtent.height;
    createParams.Feature.InTargetWidth = displayExtent.width;
    createParams.Feature.InTargetHeight = displayExtent.height;
    createParams.Feature.InPerfQualityValue = toNgxQuality(effectiveQuality);
    createParams.InFeatureCreateFlags = NVSDK_NGX_DLSS_Feature_Flags_IsHDR | NVSDK_NGX_DLSS_Feature_Flags_DepthInverted |
                                        NVSDK_NGX_DLSS_Feature_Flags_MVLowRes |
                                        NVSDK_NGX_DLSS_Feature_Flags_AutoExposure;
    createParams.InEnableOutputSubrects = false;

    res = NGX_VULKAN_CREATE_DLSS_EXT1(lveDevice.device(), cmd, 1, 1, &newHandle, params, &createParams);
  }
  lveDevice.endSingleTimeCommands(cmd);

  if (NVSDK_NGX_FAILED(res) || !newHandle) {
    std::cout << (useRR ? "DLSS-RR" : "DLSS-SR") << ": CreateFeature failed at " << renderExtent.width << "x"
              << renderExtent.height << " -> " << displayExtent.width << "x" << displayExtent.height << " (0x"
              << std::hex << static_cast<uint32_t>(res) << std::dec << ")" << std::endl;
    return;
  }

  handle_ = newHandle;
  displayExtent_ = displayExtent;
  renderExtent_ = renderExtent;
  activeQuality_ = effectiveQuality;
  activeUseRR_ = useRR;
  std::cout << (useRR ? "DLSS-RR" : "DLSS-SR") << ": created " << qualityName(effectiveQuality) << " ("
            << renderExtent.width << "x" << renderExtent.height << " -> " << displayExtent.width << "x"
            << displayExtent.height << ")" << std::endl;
#else
  (void)displayExtent;
  (void)renderExtent;
  (void)quality;
  (void)useRR;
#endif
}

bool DlssRR::evaluate(VkCommandBuffer cmd, const EvalInputs &inputs) {
#if LVE_HAS_DLSS_RR
  if (!handle_ || !params_)
    return false;
  if (!inputs.color || !inputs.output || !inputs.depth || !inputs.motionVectors)
    return false;

  NVSDK_NGX_Resource_VK resColor = makeImageResource(*inputs.color, false);
  NVSDK_NGX_Resource_VK resOutput = makeImageResource(*inputs.output, true);
  NVSDK_NGX_Resource_VK resDepth = makeImageResource(*inputs.depth, false);
  NVSDK_NGX_Resource_VK resMotion = makeImageResource(*inputs.motionVectors, false);

  if (activeUseRR_) {
    if (!inputs.diffuseAlbedo || !inputs.specularAlbedo || !inputs.normalsRoughness)
      return false;
    NVSDK_NGX_Resource_VK resAlbedo = makeImageResource(*inputs.diffuseAlbedo, false);
    NVSDK_NGX_Resource_VK resSpecular = makeImageResource(*inputs.specularAlbedo, false);
    NVSDK_NGX_Resource_VK resNormals = makeImageResource(*inputs.normalsRoughness, false);

    NVSDK_NGX_VK_DLSSD_Eval_Params eval{};
    eval.pInDiffuseAlbedo = &resAlbedo;
    eval.pInSpecularAlbedo = &resSpecular;
    eval.pInNormals = &resNormals;
    eval.pInColor = &resColor;
    eval.pInOutput = &resOutput;
    eval.pInDepth = &resDepth;
    eval.pInMotionVectors = &resMotion;
    eval.InJitterOffsetX = inputs.jitterOffset.x;
    eval.InJitterOffsetY = inputs.jitterOffset.y;
    eval.InRenderSubrectDimensions = {renderExtent_.width, renderExtent_.height};
    eval.InReset = inputs.reset ? 1 : 0;
    eval.InMVScaleX = inputs.mvScale.x;
    eval.InMVScaleY = inputs.mvScale.y;
    eval.InPreExposure = 1.f;
    eval.InExposureScale = 1.f;
    eval.InFrameTimeDeltaInMsec = std::max(inputs.frameTimeMs, 0.1f);

    const NVSDK_NGX_Result res = NGX_VULKAN_EVALUATE_DLSSD_EXT(
        cmd, static_cast<NVSDK_NGX_Handle *>(handle_), static_cast<NVSDK_NGX_Parameter *>(params_), &eval);
    return NVSDK_NGX_SUCCEED(res);
  } else {
    NVSDK_NGX_VK_DLSS_Eval_Params eval{};
    eval.Feature.pInColor = &resColor;
    eval.Feature.pInOutput = &resOutput;
    eval.pInDepth = &resDepth;
    eval.pInMotionVectors = &resMotion;
    eval.InJitterOffsetX = inputs.jitterOffset.x;
    eval.InJitterOffsetY = inputs.jitterOffset.y;
    eval.InRenderSubrectDimensions = {renderExtent_.width, renderExtent_.height};
    eval.InReset = inputs.reset ? 1 : 0;
    eval.InMVScaleX = inputs.mvScale.x;
    eval.InMVScaleY = inputs.mvScale.y;
    eval.InPreExposure = 1.f;
    eval.InExposureScale = 1.f;
    eval.InFrameTimeDeltaInMsec = std::max(inputs.frameTimeMs, 0.1f);

    const NVSDK_NGX_Result res = NGX_VULKAN_EVALUATE_DLSS_EXT(
        cmd, static_cast<NVSDK_NGX_Handle *>(handle_), static_cast<NVSDK_NGX_Parameter *>(params_), &eval);
    return NVSDK_NGX_SUCCEED(res);
  }
#else
  (void)cmd;
  (void)inputs;
  return false;
#endif
}

} // namespace lve
