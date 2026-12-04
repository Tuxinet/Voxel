#pragma once

// libs
#include <glm/glm.hpp>

// std
#include <string>

namespace lve {

// Player movement tuning (blocks, seconds). Defaults roughly match Minecraft.
struct PlayerTuning {
  float walkSpeed = 4.3f;
  float sprintSpeed = 5.6f;
  float swimSpeed = 2.2f;
  float flySpeed = 150.f; // creative
  float gravity = 32.f;
  float jumpSpeed = 9.f; // ~1.25 block jump at the default gravity
  float reach = 4.5f;               // block interaction distance in survival (creative: +0.5)
  float mouseSensitivity = 0.0025f; // radians per pixel
  bool invertMouseY = false;
};

// Everything adjustable at runtime (the debug UI edits these; the game reads them each frame).
// Colours are linear (the swapchain is sRGB).
struct Settings {
  // Camera
  float fovDegrees = 50.f;

  // World / rendering
  int worldSeed = 1337;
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
  bool translucentSorting = true; // not persisted
  bool stressRemesh = false;      // not persisted
};

// Persistence: a plain "key = value" file. Unknown keys are ignored and missing keys keep their
// defaults, so adding/removing settings never breaks an existing file.
//
// Directory: $VOXEL_CONFIG_DIR, else $XDG_CONFIG_HOME/voxel, else ~/.config/voxel.
std::string settingsDirectory();
std::string settingsFilePath();
// Returns false if the file doesn't exist or can't be read (settings stay as they are).
bool loadSettings(Settings &settings, const std::string &path);
// Writes atomically (temp file + rename). Returns false on failure.
bool saveSettings(const Settings &settings, const std::string &path);
// The file's contents for `settings`. Also used to detect unsaved changes.
std::string serializeSettings(const Settings &settings);
// Env switches (VOXEL_SEED, VOXEL_NO_SORT, VOXEL_STRESS_REMESH) win over the file; apply after
// loading. (A VOXEL_SEED override does get saved if settings are saved during that run.)
void applyEnvironmentOverrides(Settings &settings);

} // namespace lve
