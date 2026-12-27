#pragma once

#include "engine/lve_buffer.hpp"
#include "engine/lve_device.hpp"
#include "engine/lve_image.hpp"
#include "engine/lve_swap_chain.hpp"
#include "world/world_generator.hpp"

// libs
#include <glm/glm.hpp>

// std
#include <algorithm>
#include <array>
#include <chrono>
#include <cmath>
#include <cstdint>
#include <future>
#include <limits>
#include <memory>
#include <stdexcept>
#include <vector>

namespace lve {

// World-space 2D geography map around the camera for volumetric morning valley & river mist.
// Re-centers in 64-block snaps (0 ms/frame while exploring locally) and uploads a 128x128 RGBA8
// texture (1024x1024 blocks, 8 blocks/texel) into global descriptor set 0 binding 3:
//   R = floorY / 256  (world surface Y, -Y up; keeps mist above valleys/rivers and out of caves)
//   G = affinity 0..1 (high in rivers, valleys, damp lowlands/shores; low on peaks & dry deserts)
//   B,A = valley-channeled wind flow direction (packed 0..1 -> -1..1) so mist blows along valleys.
class ValleyMistMap {
public:
  static constexpr uint32_t SIZE = 128;
  static constexpr float CELL = 8.f;
  static constexpr float WORLD_SPAN = SIZE * CELL;
  static constexpr float RECENTER_SNAP = 64.f;

  explicit ValleyMistMap(LveDevice &device)
      : lveDevice{device},
        image_{device,
               {
                   {SIZE, SIZE},
                   VK_FORMAT_R8G8B8A8_UNORM,
                   VK_IMAGE_USAGE_SAMPLED_BIT | VK_IMAGE_USAGE_TRANSFER_DST_BIT,
               }} {
    VkSamplerCreateInfo samplerInfo{VK_STRUCTURE_TYPE_SAMPLER_CREATE_INFO};
    samplerInfo.magFilter = VK_FILTER_LINEAR;
    samplerInfo.minFilter = VK_FILTER_LINEAR;
    samplerInfo.mipmapMode = VK_SAMPLER_MIPMAP_MODE_NEAREST;
    samplerInfo.addressModeU = VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_EDGE;
    samplerInfo.addressModeV = VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_EDGE;
    samplerInfo.addressModeW = VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_EDGE;
    samplerInfo.maxLod = 1.f;
    if (vkCreateSampler(lveDevice.device(), &samplerInfo, nullptr, &sampler_) != VK_SUCCESS)
      throw std::runtime_error("failed to create valley mist sampler");

    const VkDeviceSize bytes = VkDeviceSize{SIZE} * SIZE * 4;
    for (auto &buf : staging_) {
      buf = std::make_unique<LveBuffer>(lveDevice, bytes, 1, VK_BUFFER_USAGE_TRANSFER_SRC_BIT,
                                        VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT | VK_MEMORY_PROPERTY_HOST_COHERENT_BIT);
      buf->map();
    }
  }

  ~ValleyMistMap() { vkDestroySampler(lveDevice.device(), sampler_, nullptr); }

  ValleyMistMap(const ValleyMistMap &) = delete;
  ValleyMistMap &operator=(const ValleyMistMap &) = delete;

  VkDescriptorImageInfo descriptorInfo() const {
    return {sampler_, image_.view(), VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL};
  }

  // xy = world XZ origin of texel (0,0), z = 1 / WORLD_SPAN, w = 1 when populated.
  glm::vec4 bounds() const { return {originXZ_.x, originXZ_.y, 1.f / WORLD_SPAN, initialized_ ? 1.f : 0.f}; }

  // Call once per frame before rendering passes. Only recomputes & uploads when the camera crosses
  // a RECENTER_SNAP boundary or the world seed changes. That takes tens of milliseconds, so it runs in the
  // background and the old map (which reaches 512 blocks) stays in use until it's done.
  void update(VkCommandBuffer cmd, int frameIndex, const std::shared_ptr<const WorldGenerator> &generator,
              glm::vec2 cameraXZ) {
    const glm::vec2 snapped = glm::floor(cameraXZ / RECENTER_SNAP) * RECENTER_SNAP;
    const glm::vec2 targetOrigin = snapped - glm::vec2{WORLD_SPAN * 0.5f};
    if (!job_.valid()) {
      if (initialized_ && generator->getSeed() == lastSeed_ && glm::length(targetOrigin - originXZ_) < 1.f)
        return;
      jobOrigin_ = targetOrigin;
      jobSeed_ = generator->getSeed();
      job_ = std::async(std::launch::async, [generator, targetOrigin] { return compute(*generator, targetOrigin); });
    }
    // The very first map is waited for: the image needs contents before anything samples it.
    if (initialized_ && job_.wait_for(std::chrono::seconds(0)) != std::future_status::ready)
      return;
    const std::vector<uint8_t> pixels = job_.get();
    staging_[frameIndex]->writeToBuffer(const_cast<uint8_t *>(pixels.data()));

    image_.transition(cmd,
                      initialized_ ? VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL : VK_IMAGE_LAYOUT_UNDEFINED,
                      VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL);
    VkBufferImageCopy region{};
    region.imageSubresource = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 0, 1};
    region.imageExtent = {SIZE, SIZE, 1};
    vkCmdCopyBufferToImage(cmd, staging_[frameIndex]->getBuffer(), image_.image(),
                           VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, 1, &region);
    image_.transition(cmd, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL);

    originXZ_ = jobOrigin_;
    lastSeed_ = jobSeed_;
    initialized_ = true;
  }

private:
  static std::vector<uint8_t> compute(const WorldGenerator &generator, glm::vec2 targetOrigin) {
    auto smoothstep = [](float e0, float e1, float x) {
      const float t = std::clamp((x - e0) / (e1 - e0), 0.f, 1.f);
      return t * t * (3.f - 2.f * t);
    };

    constexpr int N = static_cast<int>(SIZE);
    std::vector<float> surfaceH(N * N);
    std::vector<float> riverValley(N * N);
    std::vector<float> shore(N * N);
    std::vector<float> dampness(N * N);

    for (int iz = 0; iz < N; iz++) {
      const int wz = static_cast<int>(std::floor(targetOrigin.y + (iz + 0.5f) * CELL));
      for (int ix = 0; ix < N; ix++) {
        const int wx = static_cast<int>(std::floor(targetOrigin.x + (ix + 0.5f) * CELL));
        const ColumnInfo col = generator.describeColumn(wx, wz);
        const int idx = iz * N + ix;

        surfaceH[idx] = std::max(col.shape.baseHeight, static_cast<float>(SEA_LEVEL));

        const float land = smoothstep(-0.25f, -0.10f, col.climate.continentalness);
        riverValley[idx] = (1.f - smoothstep(0.f, 0.15f, col.climate.river)) * land;
        shore[idx] = smoothstep(-0.34f, -0.14f, col.climate.continentalness) *
                     (1.f - smoothstep(-0.02f, 0.20f, col.climate.continentalness));

        float damp = 0.72f + 0.28f * smoothstep(-0.25f, 0.35f, col.climate.humidity);
        switch (col.biome) {
        case Biome::Desert:
        case Biome::Badlands:
        case Biome::Savanna:
          damp = 0.08f;
          break;
        case Biome::DeepOcean:
          damp = 0.05f;
          break;
        case Biome::Ocean:
          damp = 0.22f;
          break;
        case Biome::Forest:
        case Biome::BirchForest:
        case Biome::AutumnForest:
        case Biome::MushroomFields:
        case Biome::River:
        case Biome::Swamp:
        case Biome::Jungle:
        case Biome::Taiga:
          damp = 1.0f;
          break;
        default:
          break;
        }
        dampness[idx] = damp;
      }
    }

    // Separable box blurs: radius 4 (±32 blocks) detects valleys/basins at any altitude;
    // radius 1 gives smooth slope normals for valley-channeled wind flow.
    auto boxBlur = [&](const std::vector<float> &src, int radius) {
      std::vector<float> tmp(N * N), dst(N * N);
      for (int iz = 0; iz < N; iz++) {
        for (int ix = 0; ix < N; ix++) {
          float sum = 0.f;
          int count = 0;
          for (int k = -radius; k <= radius; k++) {
            const int x = std::clamp(ix + k, 0, N - 1);
            sum += src[iz * N + x];
            count++;
          }
          tmp[iz * N + ix] = sum / static_cast<float>(count);
        }
      }
      for (int iz = 0; iz < N; iz++) {
        for (int ix = 0; ix < N; ix++) {
          float sum = 0.f;
          int count = 0;
          for (int k = -radius; k <= radius; k++) {
            const int z = std::clamp(iz + k, 0, N - 1);
            sum += tmp[z * N + ix];
            count++;
          }
          dst[iz * N + ix] = sum / static_cast<float>(count);
        }
      }
      return dst;
    };

    const std::vector<float> avgH = boxBlur(surfaceH, 4);
    const std::vector<float> smoothH = boxBlur(surfaceH, 1);

    // Local valley-basin floor (3x3 minimum, gently smoothed): keeps the mist pool horizontal
    // across valley floors and rivers so steep cliffs pierce cleanly out of the mist instead of
    // having fog curtains climb vertically up rock walls.
    std::vector<float> minH(N * N);
    for (int iz = 0; iz < N; iz++) {
      for (int ix = 0; ix < N; ix++) {
        float lo = surfaceH[iz * N + ix];
        for (int dz = -1; dz <= 1; dz++) {
          const int z = std::clamp(iz + dz, 0, N - 1);
          for (int dx = -1; dx <= 1; dx++) {
            const int x = std::clamp(ix + dx, 0, N - 1);
            lo = std::min(lo, surfaceH[z * N + x]);
          }
        }
        minH[iz * N + ix] = lo;
      }
    }
    const std::vector<float> basinH = boxBlur(minH, 1);

    const glm::vec2 baseWind = glm::normalize(glm::vec2{0.86f, 0.51f});
    std::vector<uint8_t> pixels(static_cast<size_t>(N) * N * 4);
    auto toByte = [](float v) { return static_cast<uint8_t>(std::round(std::clamp(v, 0.f, 1.f) * 255.f)); };

    for (int iz = 0; iz < N; iz++) {
      for (int ix = 0; ix < N; ix++) {
        const int idx = iz * N + ix;
        const float h = surfaceH[idx];
        const float poolH = std::min(h, basinH[idx]);
        const float valleyDepth = std::max(0.f, avgH[idx] - h);
        const float valley = smoothstep(1.5f, 14.f, valleyDepth);
        const float lowland = 1.f - smoothstep(105.f, 134.f, h);
        // Suppress mist on rising cliff walls (far above the adjacent basin floor) while keeping
        // full mist right up to the foot of the cliff.
        const float cliffMask = 1.f - smoothstep(6.f, 22.f, h - minH[idx]);

        const float affinity =
            std::clamp(std::max({riverValley[idx], valley * (0.62f + 0.38f * dampness[idx]),
                                 (lowland * 0.62f + shore[idx] * 0.50f) * dampness[idx]}) *
                           cliffMask,
                       0.f, 1.f);

        // Project prevailing breeze along terrain contours so mist channels through valleys & rivers.
        const int xm = std::max(ix - 1, 0), xp = std::min(ix + 1, N - 1);
        const int zm = std::max(iz - 1, 0), zp = std::min(iz + 1, N - 1);
        const glm::vec2 grad{(smoothH[iz * N + xp] - smoothH[iz * N + xm]) / (2.f * CELL),
                             (smoothH[zp * N + ix] - smoothH[zm * N + ix]) / (2.f * CELL)};
        const float slope = glm::length(grad);
        glm::vec2 flow = baseWind;
        if (slope > 1e-3f) {
          glm::vec2 tangent{-grad.y / slope, grad.x / slope};
          if (glm::dot(tangent, baseWind) < 0.f)
            tangent = -tangent;
          const float steer = std::clamp(slope * 2.2f, 0.f, 0.88f);
          flow = glm::normalize(glm::mix(baseWind, tangent, steer));
        }

        const float floorY = std::clamp((256.f - poolH) / 256.f, 0.f, 1.f);
        const size_t out = static_cast<size_t>(idx) * 4;
        pixels[out + 0] = toByte(floorY);
        pixels[out + 1] = toByte(affinity);
        pixels[out + 2] = toByte(flow.x * 0.5f + 0.5f);
        pixels[out + 3] = toByte(flow.y * 0.5f + 0.5f);
      }
    }

    return pixels;
  }

  LveDevice &lveDevice;
  LveImage image_;
  VkSampler sampler_ = VK_NULL_HANDLE;
  std::array<std::unique_ptr<LveBuffer>, LveSwapChain::MAX_FRAMES_IN_FLIGHT> staging_;
  glm::vec2 originXZ_{0.f};
  int lastSeed_ = std::numeric_limits<int>::min();
  bool initialized_ = false;
  std::future<std::vector<uint8_t>> job_; // the map for jobOrigin_, if one is being computed
  glm::vec2 jobOrigin_{0.f};
  int jobSeed_ = 0;
};

} // namespace lve
