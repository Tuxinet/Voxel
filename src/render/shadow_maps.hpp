#pragma once

#include "engine/lve_device.hpp"
#include "engine/lve_image.hpp"

// libs
#include <glm/glm.hpp>

// std
#include <array>
#include <memory>

namespace lve {

// Cascaded shadow maps for the sun (or the moon at night): CASCADES depth layers of one 2D
// array image, each an orthographic view along the light covering a slice of the camera
// frustum. Cascades are fitted to a bounding sphere of their slice (size independent of the
// camera's rotation) and snapped to whole texels, so shadows don't shimmer as the camera moves.
class ShadowMaps {
public:
  static constexpr int CASCADES = 4;
  static constexpr VkFormat FORMAT = VK_FORMAT_D32_SFLOAT;
  static constexpr uint32_t RESOLUTION = 2048;

  explicit ShadowMaps(LveDevice &device);
  ~ShadowMaps();
  ShadowMaps(const ShadowMaps &) = delete;
  ShadowMaps &operator=(const ShadowMaps &) = delete;

  // Fits the cascades. view: camera view matrix; fovY/aspect: camera projection; toLight: unit
  // direction towards the light; distance: how far shadows reach (blocks).
  void update(const glm::mat4 &inverseView, float fovY, float aspect, glm::vec3 toLight, float distance);

  const glm::mat4 &cascadeMatrix(int cascade) const { return matrices[cascade]; }
  float cascadeEnd(int cascade) const { return splits[cascade]; }
  float texelSize(int cascade) const { return texelWorld[cascade]; } // blocks per texel

  // Records begin/end of rendering into one cascade layer (depth cleared). Call
  // beginFrame/endFrame around all cascades (layout transitions).
  void beginFrame(VkCommandBuffer cmd);
  void beginCascade(VkCommandBuffer cmd, int cascade);
  void endCascade(VkCommandBuffer cmd);
  void endFrame(VkCommandBuffer cmd);

  // For a sampler2DArrayShadow (depth compare, linear = 2x2 PCF in hardware).
  VkDescriptorImageInfo descriptorInfo() const {
    return {compareSampler, image->view(), VK_IMAGE_LAYOUT_DEPTH_READ_ONLY_OPTIMAL};
  }

private:
  LveDevice &lveDevice;
  std::unique_ptr<LveImage> image;
  VkSampler compareSampler = VK_NULL_HANDLE;
  std::array<glm::mat4, CASCADES> matrices{};
  std::array<float, CASCADES> splits{};
  std::array<float, CASCADES> texelWorld{};
};

} // namespace lve
