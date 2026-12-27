#pragma once

#include "engine/lve_buffer.hpp"
#include "engine/lve_device.hpp"
#include "engine/lve_image.hpp"

// libs
#include <glm/gtc/packing.hpp>

// std
#include <cstdint>
#include <random>
#include <stdexcept>
#include <vector>

namespace lve {

// Random lattice values for noise2/noise3 in sky.glsl (global set binding 6): 256x256, tiling. r is random,
// g is r shifted by (37, 239), i.e. the next z slice of the 3D noise.
class NoiseTexture {
public:
  explicit NoiseTexture(LveDevice &device)
      : device{device}, image{device,
                              {{SIZE, SIZE},
                               VK_FORMAT_R16G16_SFLOAT, // always filterable, finer than 8 bits
                               VK_IMAGE_USAGE_SAMPLED_BIT | VK_IMAGE_USAGE_TRANSFER_DST_BIT}} {
    std::mt19937 random{20261227}; // fixed: the same clouds for everyone
    std::vector<float> values(SIZE * SIZE);
    for (float &v : values)
      v = static_cast<float>(random() >> 8) / 16777216.f;
    std::vector<uint32_t> texels(values.size());
    for (uint32_t y = 0; y < SIZE; y++)
      for (uint32_t x = 0; x < SIZE; x++)
        texels[y * SIZE + x] =
            glm::packHalf2x16({values[y * SIZE + x], values[(y + 239) % SIZE * SIZE + (x + 37) % SIZE]});

    LveBuffer staging{device, sizeof(uint32_t), SIZE * SIZE, VK_BUFFER_USAGE_TRANSFER_SRC_BIT,
                      VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT | VK_MEMORY_PROPERTY_HOST_COHERENT_BIT};
    staging.map();
    staging.writeToBuffer(texels.data());
    VkCommandBuffer cmd = device.beginSingleTimeCommands();
    image.transition(cmd, VK_IMAGE_LAYOUT_UNDEFINED, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL);
    VkBufferImageCopy region{};
    region.imageSubresource = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 0, 1};
    region.imageExtent = {SIZE, SIZE, 1};
    vkCmdCopyBufferToImage(cmd, staging.getBuffer(), image.image(), VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, 1, &region);
    image.transition(cmd, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL);
    device.endSingleTimeCommands(cmd);

    VkSamplerCreateInfo info{VK_STRUCTURE_TYPE_SAMPLER_CREATE_INFO};
    info.magFilter = info.minFilter = VK_FILTER_LINEAR;
    info.addressModeU = info.addressModeV = info.addressModeW = VK_SAMPLER_ADDRESS_MODE_REPEAT;
    if (vkCreateSampler(device.device(), &info, nullptr, &sampler) != VK_SUCCESS)
      throw std::runtime_error("failed to create noise sampler");
  }
  ~NoiseTexture() { vkDestroySampler(device.device(), sampler, nullptr); }
  NoiseTexture(const NoiseTexture &) = delete;
  NoiseTexture &operator=(const NoiseTexture &) = delete;

  VkDescriptorImageInfo descriptorInfo() const {
    return {sampler, image.view(), VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL};
  }

private:
  static constexpr uint32_t SIZE = 256;
  LveDevice &device;
  LveImage image;
  VkSampler sampler = VK_NULL_HANDLE;
};

} // namespace lve
