#pragma once

#include "engine/lve_camera.hpp"
#include "engine/lve_game_object.hpp"
#include "world/lve_chunk.hpp"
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

  // Deferred renderer (see SkyState for the sky/sun fields).
  alignas(16) glm::mat4 inverseProjection{1.f};
  alignas(16) glm::mat4 previousViewProjection{1.f};
  alignas(16) glm::vec4 sunDirection{0.f};  // xyz towards the sun
  alignas(16) glm::vec4 sunRadiance{0.f};   // rgb
  alignas(16) glm::vec4 moonDirection{0.f};
  alignas(16) glm::vec4 moonRadiance{0.f};
  alignas(16) glm::vec4 skyZenith{0.f};     // rgb, w = daylight 0..1
  alignas(16) glm::vec4 skyHorizon{0.f};    // rgb, w = star visibility 0..1
  alignas(16) glm::vec4 sunsetGlow{0.f};
  alignas(16) glm::vec4 ambientUp{0.f};
  alignas(16) glm::vec4 ambientDown{0.f};
  alignas(16) glm::vec4 viewport{0.f};      // width, height, 1/width, 1/height
  // x exposure compensation (EV), y bloom strength, z auto exposure (0/1), w debug view
  alignas(16) glm::vec4 renderParams{0.f};
  // x block light intensity, y emissive intensity, z frame counter, w distance fog on (0/1)
  alignas(16) glm::vec4 lightParams{0.f};
  // Cascaded shadow maps (ShadowMaps): light viewProj per cascade, cascade end distances
  // (view depth), world size of a texel per cascade, x softness (blocks), y enabled, z light
  // fade (0 when the sun/moon is at the horizon).
  alignas(16) glm::mat4 shadowMatrices[4]{};
  alignas(16) glm::vec4 cascadeSplits{0.f};
  alignas(16) glm::vec4 cascadeTexel{0.f};
  alignas(16) glm::vec4 shadowParams{0.f};
  // The one directional light everything is lit and shadowed by: the brighter of sun and moon
  // (around sunrise the sun can be brighter while still just below the horizon).
  alignas(16) glm::vec4 lightDirection{0.f};
  alignas(16) glm::vec4 lightRadiance{0.f};
  // Sub-pixel camera jitter (DLSS): xy = NDC offset added to projection[2].xy,
  // zw = pixel-space jitter offset. Zero when jitter is off.
  alignas(16) glm::vec4 jitter{0.f};
  // DLSS parameters: x = texture mip LOD bias (log2(renderWidth / displayWidth), <= 0),
  // y = seconds since the previous frame's `time` (cloud drift in motion vectors).
  alignas(16) glm::vec4 dlssParams{0.f};
  // Volumetric clouds (sky.glsl): x enabled (0/1), y coverage (0..1), z wind speed, w shadow strength
  alignas(16) glm::vec4 cloudParams{0.f};
  // Morning valley & river mist (sky.glsl / lighting.glsl):
  // x active density (0 = off), y wind speed, z max mist height above valley floor (blocks), w unused
  alignas(16) glm::vec4 mistParams{0.f};
  // ValleyMistMap world bounds: xy world XZ origin of texel (0,0), z 1/worldSpan, w valid (0/1)
  alignas(16) glm::vec4 mistMapBounds{0.f};
  // Weather (WeatherFx): x rain 0..1, y storm 0..1, z lightning flash in the clouds/sky,
  // w 1 when lightDirection/lightRadiance are a lightning bolt (no cloud shadows on it).
  alignas(16) glm::vec4 weatherParams{0.f};
  // Lightning flash centre in the clouds (xyz) and its glow radius in blocks (w).
  alignas(16) glm::vec4 lightningFlash{0.f};
  // Keep in sync with the GlobalUbo block in every shader (std140: append scalars/vec4s at the end).
};

struct FrameInfo {
  int frameIndex;
  float frameTime;
  VkCommandBuffer commandBuffer;
  LveCamera &camera;
  VkDescriptorSet globaleDescriptorSet;
  LveGameObject::Map &gameObjects;
  const std::vector<std::shared_ptr<LveChunk>> &chunks;
};
} // namespace lve