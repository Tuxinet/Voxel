#include "lve_image.hpp"

// std
#include <stdexcept>

namespace lve {

LveImage::LveImage(LveDevice &device, const Desc &desc) : lveDevice{device}, desc{desc} {
  VkImageCreateInfo info{VK_STRUCTURE_TYPE_IMAGE_CREATE_INFO};
  info.imageType = VK_IMAGE_TYPE_2D;
  info.format = desc.format;
  info.extent = {desc.extent.width, desc.extent.height, 1};
  info.mipLevels = desc.mipLevels;
  info.arrayLayers = desc.layers;
  info.samples = VK_SAMPLE_COUNT_1_BIT;
  info.tiling = VK_IMAGE_TILING_OPTIMAL;
  info.usage = desc.usage;
  info.sharingMode = VK_SHARING_MODE_EXCLUSIVE;
  info.initialLayout = VK_IMAGE_LAYOUT_UNDEFINED;

  VmaAllocationCreateInfo alloc{};
  alloc.usage = VMA_MEMORY_USAGE_AUTO_PREFER_DEVICE;
  alloc.flags = VMA_ALLOCATION_CREATE_DEDICATED_MEMORY_BIT; // render targets: own allocation
  if (vmaCreateImage(device.allocator(), &info, &alloc, &image_, &allocation_, nullptr) != VK_SUCCESS)
    throw std::runtime_error("failed to create image");

  VkImageViewCreateInfo viewInfo{VK_STRUCTURE_TYPE_IMAGE_VIEW_CREATE_INFO};
  viewInfo.image = image_;
  viewInfo.viewType = desc.viewType;
  viewInfo.format = desc.format;
  viewInfo.subresourceRange = {desc.aspect, 0, desc.mipLevels, 0, desc.layers};
  if (vkCreateImageView(device.device(), &viewInfo, nullptr, &view_) != VK_SUCCESS)
    throw std::runtime_error("failed to create image view");

  if (desc.layers > 1) {
    for (uint32_t layer = 0; layer < desc.layers; layer++) {
      VkImageViewCreateInfo layerInfo = viewInfo;
      layerInfo.viewType = VK_IMAGE_VIEW_TYPE_2D;
      layerInfo.subresourceRange = {desc.aspect, 0, desc.mipLevels, layer, 1};
      VkImageView view;
      if (vkCreateImageView(device.device(), &layerInfo, nullptr, &view) != VK_SUCCESS)
        throw std::runtime_error("failed to create image layer view");
      layerViews_.push_back(view);
    }
  }
}

LveImage::~LveImage() {
  for (VkImageView view : layerViews_)
    vkDestroyImageView(lveDevice.device(), view, nullptr);
  vkDestroyImageView(lveDevice.device(), view_, nullptr);
  vmaDestroyImage(lveDevice.allocator(), image_, allocation_);
}

void LveImage::transition(VkCommandBuffer cmd, VkImageLayout from, VkImageLayout to) const {
  VkImageMemoryBarrier2 barrier{VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER_2};
  barrier.srcStageMask = VK_PIPELINE_STAGE_2_ALL_COMMANDS_BIT;
  barrier.srcAccessMask = VK_ACCESS_2_MEMORY_WRITE_BIT;
  barrier.dstStageMask = VK_PIPELINE_STAGE_2_ALL_COMMANDS_BIT;
  barrier.dstAccessMask = VK_ACCESS_2_MEMORY_READ_BIT | VK_ACCESS_2_MEMORY_WRITE_BIT;
  barrier.oldLayout = from;
  barrier.newLayout = to;
  barrier.srcQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
  barrier.dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
  barrier.image = image_;
  barrier.subresourceRange = {desc.aspect, 0, desc.mipLevels, 0, desc.layers};
  VkDependencyInfo dep{VK_STRUCTURE_TYPE_DEPENDENCY_INFO};
  dep.imageMemoryBarrierCount = 1;
  dep.pImageMemoryBarriers = &barrier;
  vkCmdPipelineBarrier2(cmd, &dep);
}

} // namespace lve
