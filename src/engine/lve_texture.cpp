#include "lve_texture.hpp"

#include "lve_buffer.hpp"
#include "lve_model.hpp"

// libs
#define STB_IMAGE_IMPLEMENTATION
#define STBI_ONLY_PNG
#include "stb/stb_image.h"

// std
#include <algorithm>
#include <cmath>
#include <cstring>
#include <iostream>
#include <mutex>
#include <stdexcept>
#include <vector>

#ifndef ENGINE_DIR
#define ENGINE_DIR "../"
#endif

namespace lve {

std::unique_ptr<LveTextureArray> LveTextureArray::createFromSheet(LveDevice &device, const std::string &path,
                                                                  uint32_t tileSize, uint32_t tileCount) {
  const std::string fullPath = ENGINE_DIR + path;

  int width = 0, height = 0, channels = 0;
  stbi_uc *pixels = stbi_load(fullPath.c_str(), &width, &height, &channels, STBI_rgb_alpha);
  if (!pixels) {
    throw std::runtime_error("failed to load texture sheet " + fullPath + ": " + stbi_failure_reason());
  }

  if (width <= 0 || height <= 0 || width % tileSize != 0 || height % tileSize != 0) {
    stbi_image_free(pixels);
    throw std::runtime_error("texture sheet " + fullPath + " is not a whole number of " + std::to_string(tileSize) +
                             "px tiles");
  }

  // Rearrange the sheet so each tile's pixels are contiguous (one array layer after another).
  const uint32_t columns = static_cast<uint32_t>(width) / tileSize;
  const uint32_t rows = static_cast<uint32_t>(height) / tileSize;
  if (tileCount == 0 || tileCount > columns * rows) {
    stbi_image_free(pixels);
    throw std::runtime_error("texture sheet " + fullPath + " has " + std::to_string(columns * rows) +
                             " tile slots, expected " + std::to_string(tileCount) + " tiles");
  }
  const uint32_t layers = tileCount;
  const size_t rowBytes = static_cast<size_t>(tileSize) * 4;
  const size_t tileBytes = rowBytes * tileSize;

  std::vector<unsigned char> layered(tileBytes * layers);
  for (uint32_t tile = 0; tile < layers; tile++) {
    const uint32_t tileX = (tile % columns) * tileSize;
    const uint32_t tileY = (tile / columns) * tileSize;
    for (uint32_t y = 0; y < tileSize; y++) {
      const size_t src = (static_cast<size_t>(tileY + y) * static_cast<size_t>(width) + tileX) * 4;
      std::memcpy(&layered[tile * tileBytes + y * rowBytes], pixels + src, rowBytes);
    }
  }
  stbi_image_free(pixels);

  auto texture = std::make_unique<LveTextureArray>(device, layered.data(), tileSize, layers);
  std::cout << "Loaded texture array " << path << ": " << layers << " tiles of " << tileSize << "px, "
            << texture->getMipLevels() << " mip levels" << std::endl;
  return texture;
}

LveTextureArray::LveTextureArray(LveDevice &device, const unsigned char *rgbaPixels, uint32_t tileSize,
                                 uint32_t layerCount)
    : lveDevice{device}, tileSize{tileSize}, layerCount{layerCount},
      mipLevels{static_cast<uint32_t>(std::floor(std::log2(tileSize))) + 1} {
  createImage(rgbaPixels);
  createImageView();
  createSampler();
}

LveTextureArray::~LveTextureArray() {
  vkDestroySampler(lveDevice.device(), sampler, nullptr);
  vkDestroyImageView(lveDevice.device(), imageView, nullptr);
  vkDestroyImage(lveDevice.device(), image, nullptr);
  vkFreeMemory(lveDevice.device(), imageMemory, nullptr);
}

void LveTextureArray::createImage(const unsigned char *rgbaPixels) {
  const VkDeviceSize layerSize = static_cast<VkDeviceSize>(tileSize) * tileSize * 4;

  LveBuffer stagingBuffer{lveDevice, layerSize, layerCount, VK_BUFFER_USAGE_TRANSFER_SRC_BIT,
                          VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT | VK_MEMORY_PROPERTY_HOST_COHERENT_BIT};
  stagingBuffer.map();
  stagingBuffer.writeToBuffer(const_cast<unsigned char *>(rgbaPixels));

  VkImageCreateInfo imageInfo{};
  imageInfo.sType = VK_STRUCTURE_TYPE_IMAGE_CREATE_INFO;
  imageInfo.imageType = VK_IMAGE_TYPE_2D;
  imageInfo.extent = {tileSize, tileSize, 1};
  imageInfo.mipLevels = mipLevels;
  imageInfo.arrayLayers = layerCount;
  imageInfo.format = FORMAT;
  imageInfo.tiling = VK_IMAGE_TILING_OPTIMAL;
  imageInfo.initialLayout = VK_IMAGE_LAYOUT_UNDEFINED;
  // TRANSFER_SRC because mip levels are blitted from the level above.
  imageInfo.usage = VK_IMAGE_USAGE_TRANSFER_SRC_BIT | VK_IMAGE_USAGE_TRANSFER_DST_BIT | VK_IMAGE_USAGE_SAMPLED_BIT;
  imageInfo.samples = VK_SAMPLE_COUNT_1_BIT;
  imageInfo.sharingMode = VK_SHARING_MODE_EXCLUSIVE;
  lveDevice.createImageWithInfo(imageInfo, VK_MEMORY_PROPERTY_DEVICE_LOCAL_BIT, image, imageMemory);

  // Uses the graphics queue and shared command pool, same as mesh uploads.
  std::lock_guard<std::mutex> guard(LveModel::m_createBuffersMutex);
  lveDevice.transitionImageLayout(image, VK_IMAGE_LAYOUT_UNDEFINED, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, mipLevels,
                                  layerCount);
  lveDevice.copyBufferToImage(stagingBuffer.getBuffer(), image, tileSize, tileSize, layerCount);
  lveDevice.generateMipmaps(image, FORMAT, static_cast<int32_t>(tileSize), static_cast<int32_t>(tileSize), mipLevels,
                            layerCount);
}

void LveTextureArray::createImageView() {
  VkImageViewCreateInfo viewInfo{};
  viewInfo.sType = VK_STRUCTURE_TYPE_IMAGE_VIEW_CREATE_INFO;
  viewInfo.image = image;
  viewInfo.viewType = VK_IMAGE_VIEW_TYPE_2D_ARRAY;
  viewInfo.format = FORMAT;
  viewInfo.subresourceRange = {VK_IMAGE_ASPECT_COLOR_BIT, 0, mipLevels, 0, layerCount};

  if (vkCreateImageView(lveDevice.device(), &viewInfo, nullptr, &imageView) != VK_SUCCESS) {
    throw std::runtime_error("failed to create texture array image view");
  }
}

void LveTextureArray::createSampler() {
  VkSamplerCreateInfo samplerInfo{};
  samplerInfo.sType = VK_STRUCTURE_TYPE_SAMPLER_CREATE_INFO;
  // Crisp pixel-art magnification; linear + anisotropic mipmaps for clean distance filtering.
  samplerInfo.magFilter = VK_FILTER_NEAREST;
  samplerInfo.minFilter = VK_FILTER_LINEAR;
  samplerInfo.mipmapMode = VK_SAMPLER_MIPMAP_MODE_LINEAR;
  // Clamp, not repeat: faces use UV 0..1 and tiles like grass-side differ top vs bottom,
  // so repeating would bleed the opposite edge in.
  samplerInfo.addressModeU = VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_EDGE;
  samplerInfo.addressModeV = VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_EDGE;
  samplerInfo.addressModeW = VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_EDGE;
  samplerInfo.anisotropyEnable = VK_TRUE;
  samplerInfo.maxAnisotropy = std::min(16.0f, lveDevice.properties.limits.maxSamplerAnisotropy);
  samplerInfo.borderColor = VK_BORDER_COLOR_INT_OPAQUE_BLACK;
  samplerInfo.unnormalizedCoordinates = VK_FALSE;
  samplerInfo.compareEnable = VK_FALSE;
  samplerInfo.minLod = 0.0f;
  samplerInfo.maxLod = static_cast<float>(mipLevels);

  if (vkCreateSampler(lveDevice.device(), &samplerInfo, nullptr, &sampler) != VK_SUCCESS) {
    throw std::runtime_error("failed to create texture sampler");
  }
}

std::unique_ptr<LveTexture2D> LveTexture2D::createFromFile(LveDevice &device, const std::string &path) {
  const std::string fullPath = ENGINE_DIR + path;
  int width = 0, height = 0, channels = 0;
  stbi_uc *pixels = stbi_load(fullPath.c_str(), &width, &height, &channels, STBI_rgb_alpha);
  if (!pixels)
    throw std::runtime_error("failed to load 2D texture " + fullPath + ": " + stbi_failure_reason());
  auto tex = std::make_unique<LveTexture2D>(device, pixels, static_cast<uint32_t>(width), static_cast<uint32_t>(height));
  stbi_image_free(pixels);
  std::cout << "Loaded 2D texture " << path << ": " << width << "x" << height << std::endl;
  return tex;
}

LveTexture2D::LveTexture2D(LveDevice &device, const unsigned char *rgbaPixels, uint32_t width, uint32_t height)
    : lveDevice{device}, width{width}, height{height} {
  const VkDeviceSize size = static_cast<VkDeviceSize>(width) * height * 4;
  LveBuffer staging{lveDevice, size, 1, VK_BUFFER_USAGE_TRANSFER_SRC_BIT,
                    VK_MEMORY_PROPERTY_HOST_VISIBLE_BIT | VK_MEMORY_PROPERTY_HOST_COHERENT_BIT};
  staging.map();
  staging.writeToBuffer(const_cast<unsigned char *>(rgbaPixels));

  VkImageCreateInfo imageInfo{VK_STRUCTURE_TYPE_IMAGE_CREATE_INFO};
  imageInfo.imageType = VK_IMAGE_TYPE_2D;
  imageInfo.extent = {width, height, 1};
  imageInfo.mipLevels = 1;
  imageInfo.arrayLayers = 1;
  imageInfo.format = FORMAT;
  imageInfo.tiling = VK_IMAGE_TILING_OPTIMAL;
  imageInfo.initialLayout = VK_IMAGE_LAYOUT_UNDEFINED;
  imageInfo.usage = VK_IMAGE_USAGE_TRANSFER_DST_BIT | VK_IMAGE_USAGE_SAMPLED_BIT;
  imageInfo.samples = VK_SAMPLE_COUNT_1_BIT;
  imageInfo.sharingMode = VK_SHARING_MODE_EXCLUSIVE;
  lveDevice.createImageWithInfo(imageInfo, VK_MEMORY_PROPERTY_DEVICE_LOCAL_BIT, image, imageMemory);

  {
    std::lock_guard<std::mutex> guard(LveModel::m_createBuffersMutex);
    lveDevice.transitionImageLayout(image, VK_IMAGE_LAYOUT_UNDEFINED, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL, 1, 1);
    lveDevice.copyBufferToImage(staging.getBuffer(), image, width, height, 1);
    lveDevice.transitionImageLayout(image, VK_IMAGE_LAYOUT_TRANSFER_DST_OPTIMAL,
                                    VK_IMAGE_LAYOUT_SHADER_READ_ONLY_OPTIMAL, 1, 1);
  }

  VkImageViewCreateInfo viewInfo{VK_STRUCTURE_TYPE_IMAGE_VIEW_CREATE_INFO};
  viewInfo.image = image;
  viewInfo.viewType = VK_IMAGE_VIEW_TYPE_2D;
  viewInfo.format = FORMAT;
  viewInfo.subresourceRange = {VK_IMAGE_ASPECT_COLOR_BIT, 0, 1, 0, 1};
  if (vkCreateImageView(lveDevice.device(), &viewInfo, nullptr, &imageView) != VK_SUCCESS)
    throw std::runtime_error("failed to create 2D texture view");

  VkSamplerCreateInfo samplerInfo{VK_STRUCTURE_TYPE_SAMPLER_CREATE_INFO};
  samplerInfo.magFilter = VK_FILTER_NEAREST;
  samplerInfo.minFilter = VK_FILTER_NEAREST;
  samplerInfo.mipmapMode = VK_SAMPLER_MIPMAP_MODE_NEAREST;
  samplerInfo.addressModeU = VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_EDGE;
  samplerInfo.addressModeV = VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_EDGE;
  samplerInfo.addressModeW = VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_EDGE;
  samplerInfo.borderColor = VK_BORDER_COLOR_INT_OPAQUE_BLACK;
  if (vkCreateSampler(lveDevice.device(), &samplerInfo, nullptr, &sampler) != VK_SUCCESS)
    throw std::runtime_error("failed to create 2D texture sampler");
}

LveTexture2D::~LveTexture2D() {
  vkDestroySampler(lveDevice.device(), sampler, nullptr);
  vkDestroyImageView(lveDevice.device(), imageView, nullptr);
  vkDestroyImage(lveDevice.device(), image, nullptr);
  vkFreeMemory(lveDevice.device(), imageMemory, nullptr);
}

} // namespace lve
