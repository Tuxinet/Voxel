#include "shadow_maps.hpp"

// libs
#include <glm/gtc/matrix_transform.hpp>

// std
#include <cmath>
#include <stdexcept>

namespace lve {

ShadowMaps::ShadowMaps(LveDevice &device) : lveDevice{device} {
  LveImage::Desc desc;
  desc.extent = {RESOLUTION, RESOLUTION};
  desc.format = FORMAT;
  desc.usage = VK_IMAGE_USAGE_DEPTH_STENCIL_ATTACHMENT_BIT | VK_IMAGE_USAGE_SAMPLED_BIT;
  desc.layers = CASCADES;
  desc.aspect = VK_IMAGE_ASPECT_DEPTH_BIT;
  desc.viewType = VK_IMAGE_VIEW_TYPE_2D_ARRAY;
  image = std::make_unique<LveImage>(device, desc);

  VkSamplerCreateInfo info{VK_STRUCTURE_TYPE_SAMPLER_CREATE_INFO};
  info.magFilter = info.minFilter = VK_FILTER_LINEAR;
  info.mipmapMode = VK_SAMPLER_MIPMAP_MODE_NEAREST;
  info.addressModeU = info.addressModeV = info.addressModeW = VK_SAMPLER_ADDRESS_MODE_CLAMP_TO_BORDER;
  info.borderColor = VK_BORDER_COLOR_FLOAT_OPAQUE_WHITE; // outside the map: lit
  info.compareEnable = VK_TRUE;
  info.compareOp = VK_COMPARE_OP_LESS_OR_EQUAL;
  info.maxLod = 0.f;
  if (vkCreateSampler(device.device(), &info, nullptr, &compareSampler) != VK_SUCCESS)
    throw std::runtime_error("failed to create shadow sampler");
}

ShadowMaps::~ShadowMaps() { vkDestroySampler(lveDevice.device(), compareSampler, nullptr); }

void ShadowMaps::update(const glm::mat4 &inverseView, float fovY, float aspect, glm::vec3 toLight, float distance) {
  // Split distances grow quadratically: d_i = distance * ((i + 1) / CASCADES)^2.
  const float tanY = std::tan(fovY * 0.5f);
  const float tanX = tanY * aspect;
  const float a2 = tanX * tanX + tanY * tanY; // squared radial slope of the frustum corners
  const glm::vec3 eye = glm::vec3(inverseView[3]);
  const glm::vec3 forward = glm::normalize(glm::vec3(inverseView[2])); // LVE view space looks along +z

  // Light view rotation (at the origin); the eye position is added per cascade after snapping.
  const glm::mat4 lightRotation = glm::lookAtRH(glm::vec3{0.f}, -toLight, glm::vec3{0.f, 0.f, 1.f});

  frame++;
  float near = 0.1f;
  for (int i = 0; i < CASCADES; i++) {
    const float t = static_cast<float>(i + 1) / CASCADES;
    const float far = distance * t * t;
    splits[i] = far;

    // Smallest sphere around the slice [near, far], centred on the view axis.
    float centreZ = (a2 + 1.f) * (far + near) * 0.5f;
    float radius;
    if (i >= FIRST_EYE_CENTRED) {
      centreZ = 0.f;
      radius = std::sqrt(1.f + a2) * far;
    } else if (centreZ >= far) {
      centreZ = far;
      radius = std::sqrt(a2) * far;
    } else {
      radius = std::sqrt(a2 * far * far + (far - centreZ) * (far - centreZ));
    }
    const float margin = UPDATE_INTERVAL[i] > 1 ? radius * 0.08f : 0.f; // how far the view may drift
    radius = std::ceil((radius + margin) * 4.f) / 4.f; // quantised so the size never flickers
    const glm::vec3 centre = eye + forward * centreZ;

    near = far;
    refitted[i] = !valid || frame % UPDATE_INTERVAL[i] == UPDATE_PHASE[i] || radius != radii[i] ||
                  glm::distance(centre, centres[i]) > margin || glm::dot(toLight, lights[i]) < 0.9999f;
    if (!refitted[i])
      continue;
    centres[i] = centre;
    lights[i] = toLight;
    radii[i] = radius;

    // Snap the centre to whole texels in light space.
    const float texel = 2.f * radius / static_cast<float>(RESOLUTION);
    glm::vec3 lightCentre = glm::vec3(lightRotation * glm::vec4(centre, 1.f));
    lightCentre.x = std::floor(lightCentre.x / texel) * texel;
    lightCentre.y = std::floor(lightCentre.y / texel) * texel;

    // Orthographic box around the sphere; casters up to 320 blocks towards the light count too
    // (mountains shading valleys). Depth clamp keeps anything beyond that from clipping.
    constexpr float CASTER_REACH = 320.f;
    const glm::mat4 projection =
        glm::orthoRH_ZO(lightCentre.x - radius, lightCentre.x + radius, lightCentre.y - radius,
                        lightCentre.y + radius, -lightCentre.z - radius - CASTER_REACH, -lightCentre.z + radius);
    matrices[i] = projection * lightRotation;
    texelWorld[i] = texel;
  }
  valid = true;
}

void ShadowMaps::beginFrame(VkCommandBuffer cmd) {
  image->transition(cmd, initialized ? VK_IMAGE_LAYOUT_DEPTH_READ_ONLY_OPTIMAL : VK_IMAGE_LAYOUT_UNDEFINED,
                    VK_IMAGE_LAYOUT_DEPTH_ATTACHMENT_OPTIMAL); // keeps the cascades that aren't redrawn
  initialized = true;
}

void ShadowMaps::beginCascade(VkCommandBuffer cmd, int cascade) {
  VkRenderingAttachmentInfo depth{VK_STRUCTURE_TYPE_RENDERING_ATTACHMENT_INFO};
  depth.imageView = image->layerView(static_cast<uint32_t>(cascade));
  depth.imageLayout = VK_IMAGE_LAYOUT_DEPTH_ATTACHMENT_OPTIMAL;
  depth.loadOp = VK_ATTACHMENT_LOAD_OP_CLEAR;
  depth.storeOp = VK_ATTACHMENT_STORE_OP_STORE;
  depth.clearValue.depthStencil = {1.f, 0};
  VkRenderingInfo info{VK_STRUCTURE_TYPE_RENDERING_INFO};
  info.renderArea = {{0, 0}, {RESOLUTION, RESOLUTION}};
  info.layerCount = 1;
  info.pDepthAttachment = &depth;
  vkCmdBeginRendering(cmd, &info);
  VkViewport viewport{0.f, 0.f, static_cast<float>(RESOLUTION), static_cast<float>(RESOLUTION), 0.f, 1.f};
  VkRect2D scissor{{0, 0}, {RESOLUTION, RESOLUTION}};
  vkCmdSetViewport(cmd, 0, 1, &viewport);
  vkCmdSetScissor(cmd, 0, 1, &scissor);
}

void ShadowMaps::endCascade(VkCommandBuffer cmd) { vkCmdEndRendering(cmd); }

void ShadowMaps::endFrame(VkCommandBuffer cmd) {
  image->transition(cmd, VK_IMAGE_LAYOUT_DEPTH_ATTACHMENT_OPTIMAL, VK_IMAGE_LAYOUT_DEPTH_READ_ONLY_OPTIMAL);
}

} // namespace lve
