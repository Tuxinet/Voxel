#pragma once

#include "lve_device.hpp"

// std
#include <cstdint>

namespace lve {

// A VMA-allocated 2D image (optionally an array) with a view covering all of it. For render
// targets, storage images and shadow maps. Not copyable; recreate it to resize.
class LveImage {
public:
  struct Desc {
    VkExtent2D extent{};
    VkFormat format = VK_FORMAT_R8G8B8A8_UNORM;
    VkImageUsageFlags usage = 0;
    uint32_t layers = 1;
    uint32_t mipLevels = 1;
    VkImageAspectFlags aspect = VK_IMAGE_ASPECT_COLOR_BIT;
    VkImageViewType viewType = VK_IMAGE_VIEW_TYPE_2D;
  };

  LveImage(LveDevice &device, const Desc &desc);
  ~LveImage();

  LveImage(const LveImage &) = delete;
  LveImage &operator=(const LveImage &) = delete;

  VkImage image() const { return image_; }
  VkImageView view() const { return view_; }
  VkFormat format() const { return desc.format; }
  VkExtent2D extent() const { return desc.extent; }
  const Desc &description() const { return desc; }

  // A view of a single array layer (e.g. one shadow cascade as a render target).
  VkImageView layerView(uint32_t layer) const { return layerViews_.empty() ? view_ : layerViews_[layer]; }

  // Records a full-image layout transition (synchronization2, conservative all-commands scope).
  void transition(VkCommandBuffer cmd, VkImageLayout from, VkImageLayout to) const;

private:
  LveDevice &lveDevice;
  Desc desc;
  VkImage image_ = VK_NULL_HANDLE;
  VmaAllocation allocation_ = VK_NULL_HANDLE;
  VkImageView view_ = VK_NULL_HANDLE;
  std::vector<VkImageView> layerViews_;
};

} // namespace lve
