#pragma once

#include "lve_camera.hpp"
#include "lve_game_object.hpp"
#include "lve_chunk.hpp"
// lib
#include <vulkan/vulkan.h>

namespace lve {

#define MAX_LIGHTS 10

struct PointLight {
  glm::vec4 position{}; // ignore w, vec4 because of memory alignment
  glm::vec4 color{};    // w is intensity
};

struct GlobalUbo {
  glm::mat4 projection{1.f};
  glm::mat4 view{1.f};
  glm::mat4 inverseView{1.f};
  glm::vec4 sunPosition{0.5f, -0.5f, 0.5f, .0f};
  glm::vec4 globalSunColor{1.f, 1.f, 1.f, 0.5f};
  glm::vec4 ambientColor{1.f, 1.f, 1.f, .3f}; // w is intensity
  PointLight pointLights[MAX_LIGHTS];
  int numLights;
  float time; // seconds since start (texture animation)
  // vec4s are 16-byte aligned in std140; glm's aren't by default, hence alignas.
  alignas(16) glm::vec4 fogColor{0.f};  // rgb; also used as the sky/clear colour
  // x = start distance, y = end distance (linear), z = 1 when the camera is underwater,
  // w = density (> 0 switches to exponential fog)
  alignas(16) glm::vec4 fogParams{0.f};
  alignas(16) glm::vec4 skyColor{0.f}; // rgb; reflected by water, seen through its surface from below
  // Keep in sync with the GlobalUbo block in every shader (std140: append scalars/vec4s at the end).
};

struct FrameInfo {
  int frameIndex;
  float frameTime;
  VkCommandBuffer commandBuffer;
  LveCamera &camera;
  VkDescriptorSet globaleDescriptorSet;
  LveGameObject::Map &gameObjects;
  std::vector<std::shared_ptr<LveChunk>> chunks;
};
} // namespace lve