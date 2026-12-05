#pragma once

#include "lve_device.hpp"
#include "lve_swap_chain.hpp"

// std
#include <array>
#include <cstdint>
#include <string>
#include <vector>

namespace lve {

// Lightweight per-pass Vulkan GPU timestamp profiler (MAX_FRAMES_IN_FLIGHT query pools, read back
// once that frame slot's fence has completed — zero extra GPU stalls).
class GpuProfiler {
public:
  static constexpr uint32_t MAX_ZONES = 16;
  static constexpr uint32_t QUERIES_PER_FRAME = MAX_ZONES * 2;

  struct ZoneTiming {
    const char *name = "";
    float ms = 0.f;
  };

  explicit GpuProfiler(LveDevice &device) : lveDevice{device} {
    nsPerTick_ = static_cast<double>(device.properties.limits.timestampPeriod);
    VkQueryPoolCreateInfo info{VK_STRUCTURE_TYPE_QUERY_POOL_CREATE_INFO};
    info.queryType = VK_QUERY_TYPE_TIMESTAMP;
    info.queryCount = QUERIES_PER_FRAME;
    for (int i = 0; i < LveSwapChain::MAX_FRAMES_IN_FLIGHT; i++) {
      if (vkCreateQueryPool(lveDevice.device(), &info, nullptr, &pools_[i]) != VK_SUCCESS)
        pools_[i] = VK_NULL_HANDLE;
    }
  }

  ~GpuProfiler() {
    for (VkQueryPool p : pools_)
      if (p != VK_NULL_HANDLE)
        vkDestroyQueryPool(lveDevice.device(), p, nullptr);
  }

  GpuProfiler(const GpuProfiler &) = delete;
  GpuProfiler &operator=(const GpuProfiler &) = delete;

  // Call right after beginFrame() (when frameIndex's previous GPU execution has finished).
  void beginFrame(VkCommandBuffer cmd, int frameIndex) {
    activeFrame_ = frameIndex;
    VkQueryPool pool = pools_[frameIndex];
    if (pool == VK_NULL_HANDLE || nsPerTick_ <= 0.0)
      return;

    const uint32_t prevCount = zoneCounts_[frameIndex];
    if (prevCount > 0) {
      std::array<uint64_t, QUERIES_PER_FRAME> raw{};
      const VkResult res = vkGetQueryPoolResults(
          lveDevice.device(), pool, 0, prevCount * 2, raw.size() * sizeof(uint64_t), raw.data(), sizeof(uint64_t),
          VK_QUERY_RESULT_64_BIT);
      if (res == VK_SUCCESS) {
        results_.clear();
        totalMs_ = 0.f;
        uint64_t minT = UINT64_MAX, maxT = 0;
        for (uint32_t i = 0; i < prevCount; i++) {
          const uint64_t t0 = raw[i * 2];
          const uint64_t t1 = raw[i * 2 + 1];
          const float ms = t1 >= t0 ? static_cast<float>((t1 - t0) * nsPerTick_ * 1e-6) : 0.f;
          results_.push_back({zoneNames_[frameIndex][i], ms});
          if (t0 < minT)
            minT = t0;
          if (t1 > maxT)
            maxT = t1;
        }
        if (maxT >= minT && minT != UINT64_MAX)
          totalMs_ = static_cast<float>((maxT - minT) * nsPerTick_ * 1e-6);
      }
    }

    vkCmdResetQueryPool(cmd, pool, 0, QUERIES_PER_FRAME);
    zoneCounts_[frameIndex] = 0;
  }

  int beginZone(VkCommandBuffer cmd, const char *name) {
    if (activeFrame_ < 0 || pools_[activeFrame_] == VK_NULL_HANDLE)
      return -1;
    const uint32_t idx = zoneCounts_[activeFrame_];
    if (idx >= MAX_ZONES)
      return -1;
    zoneNames_[activeFrame_][idx] = name;
    zoneCounts_[activeFrame_] = idx + 1;
    vkCmdWriteTimestamp(cmd, VK_PIPELINE_STAGE_TOP_OF_PIPE_BIT, pools_[activeFrame_], idx * 2);
    return static_cast<int>(idx);
  }

  void endZone(VkCommandBuffer cmd, int zone) {
    if (zone < 0 || activeFrame_ < 0 || pools_[activeFrame_] == VK_NULL_HANDLE)
      return;
    vkCmdWriteTimestamp(cmd, VK_PIPELINE_STAGE_BOTTOM_OF_PIPE_BIT, pools_[activeFrame_],
                        static_cast<uint32_t>(zone) * 2 + 1);
  }

  const std::vector<ZoneTiming> &results() const { return results_; }
  float totalGpuMs() const { return totalMs_; }

private:
  LveDevice &lveDevice;
  double nsPerTick_ = 0.0;
  std::array<VkQueryPool, LveSwapChain::MAX_FRAMES_IN_FLIGHT> pools_{};
  std::array<uint32_t, LveSwapChain::MAX_FRAMES_IN_FLIGHT> zoneCounts_{};
  std::array<std::array<const char *, MAX_ZONES>, LveSwapChain::MAX_FRAMES_IN_FLIGHT> zoneNames_{};
  int activeFrame_ = -1;
  std::vector<ZoneTiming> results_;
  float totalMs_ = 0.f;
};

} // namespace lve
