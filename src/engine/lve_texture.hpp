#pragma once

#include "lve_device.hpp"

// std
#include <memory>
#include <string>

namespace lve {

// A 2D texture array built from a tile sheet: one array layer per tile, read row-major
// (layer = row * columns + column). Sampled in shaders as sampler2DArray with (u, v, layer).
// Each tile exists once in GPU memory; meshes only reference tiles by layer index.
class LveTextureArray {
public:
  // Loads `path` (relative to the engine dir, like models/shaders) and slices the first
  // `tileCount` square tiles of `tileSize` pixels into layers. Throws if the sheet isn't a
  // whole number of tiles or holds fewer than `tileCount`.
  static std::unique_ptr<LveTextureArray> createFromSheet(LveDevice &device, const std::string &path,
                                                          uint32_t tileSize, uint32_t tileCount);

  LveTextureArray(LveDevice &device, const unsigned char *rgbaPixels, uint32_t tileSize, uint32_t layerCount);
  ~LveTextureArray();

  LveTextureArray(const LveTextureArray &) = delete;
  LveTextureArray &operator=(const LveTextureArray &) = delete;

  VkDescriptorImageInfo descriptorInfo() const {
    return VkDescriptorImageInfo{sampler, imageView, VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL};
  }

  uint32_t getLayerCount() const { return layerCount; }
  uint32_t getTileSize() const { return tileSize; }
  uint32_t getMipLevels() const { return mipLevels; }
  VkSampler getSampler() const { return sampler; }
  // A 2D view of one layer (e.g. a UI icon). The caller destroys it.
  VkImageView createLayerView(uint32_t layer) const {
    VkImageViewCreateInfo viewInfo{VK_STRUCTURE_TYPE_IMAGE_VIEW_CREATE_INFO};
    viewInfo.image = image;
    viewInfo.viewType = VK_IMAGE_VIEW_TYPE_2D;
    viewInfo.format = FORMAT;
    viewInfo.subresourceRange = {VK_IMAGE_ASPECT_COLOR_BIT, 0, mipLevels, layer, 1};
    VkImageView view = VK_NULL_HANDLE;
    vkCreateImageView(lveDevice.device(), &viewInfo, nullptr, &view);
    return view;
  }

private:
  void createImage(const unsigned char *rgbaPixels);
  void createImageView();
  void createSampler();

  static constexpr VkFormat FORMAT = VK_FORMAT_R8G8B8A8_SRGB;

  LveDevice &lveDevice;
  uint32_t tileSize;
  uint32_t layerCount;
  uint32_t mipLevels;

  VkImage image = VK_NULL_HANDLE;
  VkDeviceMemory imageMemory = VK_NULL_HANDLE;
  VkImageView imageView = VK_NULL_HANDLE;
  VkSampler sampler = VK_NULL_HANDLE;
};

// A single 2D nearest-filtered RGBA8 sRGB texture (e.g. textures/items.png for UI item icons).
class LveTexture2D {
public:
  static std::unique_ptr<LveTexture2D> createFromFile(LveDevice &device, const std::string &path);

  LveTexture2D(LveDevice &device, const unsigned char *rgbaPixels, uint32_t width, uint32_t height);
  ~LveTexture2D();

  LveTexture2D(const LveTexture2D &) = delete;
  LveTexture2D &operator=(const LveTexture2D &) = delete;

  uint32_t getWidth() const { return width; }
  uint32_t getHeight() const { return height; }
  VkImageView getImageView() const { return imageView; }
  VkSampler getSampler() const { return sampler; }

private:
  static constexpr VkFormat FORMAT = VK_FORMAT_R8G8B8A8_SRGB;

  LveDevice &lveDevice;
  uint32_t width = 0;
  uint32_t height = 0;
  VkImage image = VK_NULL_HANDLE;
  VkDeviceMemory imageMemory = VK_NULL_HANDLE;
  VkImageView imageView = VK_NULL_HANDLE;
  VkSampler sampler = VK_NULL_HANDLE;
};

} // namespace lve
