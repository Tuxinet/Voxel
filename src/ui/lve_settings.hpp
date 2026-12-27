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
  // Simplified terrain beyond the render distance, out to this many chunks (0 = off).
  int distantTerrainChunks = 64;
  bool distanceFog = true;
  float fogStartFraction = 0.55f; // fog starts at this fraction of the visible distance
  bool clouds = true;
  float cloudCoverage = 0.50f; // 0 clear .. 1 overcast
  float cloudSpeed = 1.0f;     // wind drift multiplier
  bool cloudShadows = true;    // subtle drifting shadows cast onto terrain
  // Weather (game/weather.hpp WeatherMode): 0 auto cycle, 1 clear, 2 rain, 3 thunderstorm.
  // Applied by the host's server; VOXEL_WEATHER=auto|clear|rain|thunder.
  int weatherMode = 0;
  float audioVolume = 0.8f; // master volume (VOXEL_MUTE=1 disables audio entirely)
  bool morningFog = true;         // volumetric mist drifting through valleys and along rivers
  bool morningFogOnly = true;     // only active around dawn/morning (uncheck for all-day valley mist)
  float morningFogDensity = 1.0f; // density multiplier (0..2.5)
  float morningFogSpeed = 1.0f;   // wind speed multiplier

  // Day/night (lve_sky.hpp). Time isn't persisted: every run starts at the default.
  float timeOfDay = 10.f; // hours, 0..24 (6 sunrise, 18 sunset)
  float dayLengthMinutes = 20.f;
  bool timePaused = false; // not persisted

  // Rendering (DeferredRenderer)
  bool autoExposure = true;
  float exposureCompensation = 0.f; // EV
  float bloomStrength = 0.06f;
  float blockLightIntensity = 1.5f;
  float emissiveIntensity = 3.f;
  // Render path: 0 raster, 1 ray-traced hybrid, 2 path traced (RT paths need ray tracing support;
  // without it the game falls back to raster). Reference: path traced, accumulating forever
  // while nothing changes (not persisted).
  int renderPath = 1;
  bool referenceMode = false;
  int pathBounces = 4;
  int pathSamples = 1;
  bool rtDenoise = true;
  // Without DLSS: fraction of the display resolution (per axis) the world is rendered at; the UI
  // stays sharp. 0 = automatic: native on discrete GPUs, about 1.6 megapixels on integrated ones.
  float renderScale = 0.f;
  int dlssMode = 0;    // 0 Off, 1 DLAA, 2 Quality, 3 Balanced, 4 Performance, 5 Ultra Performance
  bool dlssRR = false; // NVIDIA DLSS Ray Reconstruction (replaces built-in denoiser when available)
  bool restir = true; // ReSTIR block light (else plain per-pixel light sampling)
  float sunAngle = 1.2f; // degrees: angular radius used for soft RT sun shadows
  bool shadows = true;
  float shadowDistance = 256.f; // blocks covered by the shadow cascades
  float shadowSoftness = 0.12f; // PCF radius in blocks
  int debugView = 0; // 0 final, 1 albedo, 2 normals, 3 AO, 4 sky light, 5 block light, 6 shadows,
                     // 7 light only, 8 accumulated samples; not persisted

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
