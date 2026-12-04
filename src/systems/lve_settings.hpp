#pragma once

// libs
#include <glm/glm.hpp>

// std
#include <cstdlib>

namespace lve {

// Player movement tuning (blocks, seconds). Defaults roughly match Minecraft.
struct PlayerTuning {
  float walkSpeed = 4.3f;
  float sprintSpeed = 5.6f;
  float swimSpeed = 2.2f;
  float flySpeed = 150.f; // creative
  float gravity = 32.f;
  float jumpSpeed = 9.f; // ~1.25 block jump at the default gravity
  float mouseSensitivity = 0.0025f; // radians per pixel
  bool invertMouseY = false;
};

// Everything adjustable at runtime (the debug UI edits these; the game reads them each frame).
// Colours are linear (the swapchain is sRGB).
struct Settings {
  // Camera
  float fovDegrees = 50.f;

  // World / rendering
  int renderDistanceChunks = 15;
  bool distanceFog = true;
  float fogStartFraction = 0.55f; // fog starts at this fraction of the visible distance
  glm::vec3 skyColor{0.2f, 0.4f, 0.9f};
  glm::vec3 sunDirection{0.5f, -0.5f, 0.5f}; // towards the sun (-Y is up)
  float sunIntensity = 0.5f;
  float ambientIntensity = 0.3f;

  PlayerTuning player{};

  // Debug
  bool showStatsOverlay = true;
  bool translucentSorting = std::getenv("VOXEL_NO_SORT") == nullptr;
  bool stressRemesh = std::getenv("VOXEL_STRESS_REMESH") != nullptr;
};

} // namespace lve
